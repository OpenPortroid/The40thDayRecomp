// coop_invite.cpp - Invites to a co-op game without Xbox Live.
//
// On the console a Private Co-op Game is joined by invitation only: the host
// presses "Invite", the Xbox guide lists friends (XShowGameInviteUI), Live
// delivers the invite, and when the friend accepts it the guide sends the
// title XN_LIVE_INVITE_ACCEPTED; the title then asks XInviteGetAcceptedInfo
// for the host's session (XINVITE_INFO: invitee and inviter XUIDs, title,
// XSESSION_INFO = session id, host XNADDR, key exchange key) and joins it.
// There is no Live here, so this file is the guide and the delivery:
//
// - Presence (UDP ao2_invite_port, 18491): every game announces itself
//   (HELLO) to the local networks' broadcast addresses, to the players in
//   ao2_friends, to ao2_coop_host and to the players it already knows, every
//   few seconds; whoever hears it answers (HERE). A player behind NAT is
//   reached through the address its own announcement came from, so one of
//   the two only needs to be reachable (VPN / LAN / forwarded port).
// - The game's invite / friends UI (XamShowGameInviteUI sub_82E964E8,
//   XamShowFriendsUI sub_82E96498) opens the players window (perf_host.h
//   OpenWindow) instead: the players found, an Invite button each, an address
//   field for anyone not found.
// - An invite carries the lobby game this machine hosts on its built-in EA
//   server (ea_server.cpp FindHostedGame: XB360SESS = the Live session id,
//   the host's XNADDR and XUID). The invited player sees a notice (perf_host.h
//   SetNotice) and accepts with ao2_invite_accept_key (F6) or in the players
//   window; then its game is pointed at the inviter's EA server
//   (net_title_server_ip) and gets XN_LIVE_INVITE_ACCEPTED (0x02000002).
// - The title then calls XInviteGetAcceptedInfo (sub_82FCCDF0, XMsgInProcessCall
//   0xFC / 0x58023; the SDK has no answer), answered here with the invite:
//   the game's notification handler (sub_82D64B20) passes it to the Plasma
//   manager's listener (sub_82C85BC8, vfunc +4), and DirtySock's
//   NetConnStatus('invt') (sub_82321528) reads it the same way.
//
// Packets: "AO2I1 <TYPE>\n" then "key=value\n" lines. HELLO / HERE (name,
// hosting, game state), INVITE (id, name, xuid, session, xnaddr, server),
// ACK (id), ANSWER (id, accepted), SKIP (frame: the partner skipped a movie),
// TELEPORT (frame, to, move: the partner's debug teleport, coop_teleport.cpp).
// MLISTQ / MLIST / MGETQ / MDAT / MNO: a partner's custom masks (below, "Custom masks").
// HELLO / HERE also carry the simulation settings (decouple.cpp): own
// (sim_d, sim_hz) and in effect (eff_d, eff_hz); in a network game HERE goes
// to the known players every second.
#include "coop_invite.h"

#include "coop.h"
#include "cutscene_skip.h"
#include "perf_host.h"
#include "ea_server.h"
#include "openportroid.h"
#include "openportroid_net.h"
#include "steam_net.h"
#include "log_files.h"
#include "mask_locker.h"
#include "ui_theme.h"
#include "game_language.h"

// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
// clang-format on

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(ao2_invites, true, "Online",
                    "Invites to a co-op game (Private Co-op): the game's invite / friends buttons open the "
                    "players window; other players on the LAN / VPN and in ao2_friends are found automatically.");
REXCVAR_DEFINE_UINT32(ao2_invite_port, 18491, "Online",
                      "UDP port of the invite / presence service (the same for all players).");
REXCVAR_DEFINE_STRING(ao2_friends, "", "Online",
                      "Players to look for besides the local networks: IP addresses (or ip:port), comma "
                      "separated - e.g. a friend's Radmin VPN / public address.");
REXCVAR_DEFINE_STRING(ao2_invite_accept_key, "F6", "Online", "Key that accepts the invite on the screen.");
REXCVAR_DEFINE_STRING(ao2_players_key, "F8", "Online",
                      "Key that opens the players window (invites); empty = none.");

REXCVAR_DECLARE(bool, ao2_coop_server);
REXCVAR_DECLARE(std::string, ao2_coop_host);

extern "C" REX_FUNC(sub_82E93A58);

namespace
{
  using Clock = std::chrono::steady_clock;
  using Fields = std::vector<std::pair<std::string, std::string>>;

  constexpr char kMagic[] = "AO2I1";
  constexpr uint32_t kInviteAccepted = 0x02000002; // XN_LIVE_INVITE_ACCEPTED
  constexpr auto kPeerTimeout = std::chrono::seconds(30);
  constexpr auto kInviteLifetime = std::chrono::minutes(3);

  // -------------------------------------------------------------------------
  // Log (invite.log)
  // -------------------------------------------------------------------------

  std::mutex g_log_mutex;

  void Log(const char *fmt, ...)
  {
    std::lock_guard lock(g_log_mutex);
    static FILE *f = ao2::OpenLogFile("invite.log");
    if (!f)
    {
      return;
    }
    std::time_t now = std::time(nullptr);
    std::tm local = {};
    localtime_s(&local, &now);
    std::fprintf(f, "[%02d:%02d:%02d] ", local.tm_hour, local.tm_min, local.tm_sec);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  // -------------------------------------------------------------------------
  // Addresses
  // -------------------------------------------------------------------------

  struct Address
  {
    uint32_t ip = 0;   // network order
    uint16_t port = 0; // host order
    bool operator<(const Address &o) const { return ip != o.ip ? ip < o.ip : port < o.port; }
    bool operator==(const Address &o) const { return ip == o.ip && port == o.port; }
  };

  std::string IpString(uint32_t ip)
  {
    char buf[INET_ADDRSTRLEN] = {};
    in_addr a = {};
    a.s_addr = ip;
    inet_ntop(AF_INET, &a, buf, sizeof(buf));
    return buf;
  }

  // An OpenPortroid or Steam player's virtual address (openportroid.h,
  // steam_net.h) is not one: it is another PC.
  bool IsLoopback(uint32_t ip)
  {
    return (ntohl(ip) >> 24) == 127 && !ao2::opnet::IsVirtual(ip) && !ao2::steam::IsVirtual(ip);
  }

  uint16_t Port()
  {
    return uint16_t(REXCVAR_GET(ao2_invite_port));
  }

  // "1.2.3.4" or "1.2.3.4:port" (a host name is looked up).
  bool ParseAddress(std::string text, Address *out)
  {
    text.erase(std::remove_if(text.begin(), text.end(), [](char c) { return c == ' ' || c == '\t'; }), text.end());
    if (text.empty())
    {
      return false;
    }
    out->port = Port();
    size_t colon = text.find(':');
    if (colon != std::string::npos)
    {
      int port = std::atoi(text.c_str() + colon + 1);
      if (port > 0 && port < 65536)
      {
        out->port = uint16_t(port);
      }
      text.resize(colon);
    }
    in_addr a = {};
    if (inet_pton(AF_INET, text.c_str(), &a) == 1)
    {
      out->ip = a.s_addr;
      return true;
    }
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (getaddrinfo(text.c_str(), nullptr, &hints, &res) != 0 || !res)
    {
      return false;
    }
    out->ip = reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
    return true;
  }

  std::vector<Address> ParseList(const std::string &list)
  {
    std::vector<Address> out;
    size_t start = 0;
    while (start <= list.size())
    {
      size_t end = list.find_first_of(",;", start);
      if (end == std::string::npos)
      {
        end = list.size();
      }
      Address a;
      if (ParseAddress(list.substr(start, end - start), &a))
      {
        out.push_back(a);
      }
      start = end + 1;
    }
    return out;
  }

  // The directed broadcast address of every active adapter (Radmin VPN
  // passes those on), plus the limited broadcast.
  std::vector<uint32_t> BroadcastAddresses()
  {
    std::vector<uint32_t> out = {htonl(INADDR_BROADCAST)};
    ULONG size = 32 * 1024;
    std::vector<uint8_t> buffer(size);
    auto *list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) == ERROR_BUFFER_OVERFLOW)
    {
      buffer.resize(size);
      list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    }
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) != NO_ERROR)
    {
      return out;
    }
    for (auto *a = list; a; a = a->Next)
    {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
      {
        continue;
      }
      for (auto *u = a->FirstUnicastAddress; u; u = u->Next)
      {
        uint32_t ip = ntohl(reinterpret_cast<sockaddr_in *>(u->Address.lpSockaddr)->sin_addr.s_addr);
        uint32_t prefix = u->OnLinkPrefixLength;
        if (prefix == 0 || prefix >= 31)
        {
          continue;
        }
        uint32_t mask = prefix ? ~0u << (32 - prefix) : 0;
        uint32_t bcast = htonl(ip | ~mask);
        if (std::find(out.begin(), out.end(), bcast) == out.end())
        {
          out.push_back(bcast);
        }
      }
    }
    return out;
  }

  std::string LocalName()
  {
    std::string name = rex::cvar::GetFlagByName("net_gamertag");
    if (name.empty())
    {
      char host[256] = {};
      gethostname(host, sizeof(host) - 1);
      name = host[0] ? host : "Player";
    }
    if (name.size() > 15)
    {
      name.resize(15); // as the SDK cuts the gamertag
    }
    return name;
  }

  // -------------------------------------------------------------------------
  // Packets
  // -------------------------------------------------------------------------

  std::string Get(const Fields &fields, std::string_view key, std::string_view fallback = "")
  {
    for (const auto &[k, v] : fields)
    {
      if (k == key)
      {
        return v;
      }
    }
    return std::string(fallback);
  }

  std::string Build(const std::string &type, const Fields &fields)
  {
    std::string out = std::string(kMagic) + " " + type + "\n";
    for (const auto &[k, v] : fields)
    {
      out += k + "=" + v + "\n";
    }
    return out;
  }

  bool Parse(const char *data, size_t n, std::string *type, Fields *fields)
  {
    std::string text(data, n);
    size_t eol = text.find('\n');
    std::string head = text.substr(0, eol);
    if (head.rfind(std::string(kMagic) + " ", 0) != 0)
    {
      return false;
    }
    *type = head.substr(sizeof(kMagic));
    size_t at = eol == std::string::npos ? text.size() : eol + 1;
    while (at < text.size())
    {
      size_t end = text.find('\n', at);
      if (end == std::string::npos)
      {
        end = text.size();
      }
      std::string line = text.substr(at, end - at);
      size_t eq = line.find('=');
      if (eq != std::string::npos)
      {
        fields->emplace_back(line.substr(0, eq), line.substr(eq + 1));
      }
      at = end + 1;
    }
    return true;
  }

  std::string Hex(const std::vector<uint8_t> &bytes)
  {
    static const char kDigits[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : bytes)
    {
      out += kDigits[b >> 4];
      out += kDigits[b & 15];
    }
    return out;
  }

  std::vector<uint8_t> Unhex(const std::string &text)
  {
    std::vector<uint8_t> out;
    auto nibble = [](char c) -> int {
      if (c >= '0' && c <= '9')
        return c - '0';
      if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
      if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
      return -1;
    };
    for (size_t i = 0; i + 1 < text.size(); i += 2)
    {
      int hi = nibble(text[i]), lo = nibble(text[i + 1]);
      if (hi < 0 || lo < 0)
      {
        return {};
      }
      out.push_back(uint8_t(hi << 4 | lo));
    }
    return out;
  }

  // -------------------------------------------------------------------------
  // State
  // -------------------------------------------------------------------------

  struct Peer
  {
    Address address;
    std::string name;
    std::string state; // menu / lobby / game
    bool hosting = false;
    std::string room;    // the game it hosts: "public", "private" or "" (none)
    std::string chapter; // ... starting at this checkpoint ("01_02")
    int players = 0;     // ... with this many players
    Clock::time_point seen;
    bool sim_known = false;
    ao2::invite::SimSettings sim_own, sim_effective;
  };

  enum class SentState
  {
    kSending,
    kDelivered,
    kAccepted,
    kDeclined,
    kFailed,
  };

  struct SentInvite
  {
    uint32_t id = 0;
    Address to;
    std::string name;
    std::string packet;
    SentState state = SentState::kSending;
    int tries = 0;
    Clock::time_point next_send;
    Clock::time_point since = Clock::now(); // sent, or answered
  };

  // An invite nobody joined through this long may be sent again.
  constexpr auto kReinviteAfter = std::chrono::seconds(15);

  struct ReceivedInvite
  {
    uint32_t id = 0;
    Address from;
    std::string name;
    uint64_t inviter_xuid = 0;
    uint64_t session_id = 0;
    std::vector<uint8_t> xnaddr; // 36 bytes, addresses already the inviter's
    std::string server_ip;       // the inviter's EA server
    std::string server_text;     // ... as the invite named it
    bool is_private = false;
    Clock::time_point received;
  };

  // A player this one played a co-op game with (recent_players.txt in the user data folder, newest first).
  struct RecentPlayer
  {
    std::string name;
    int64_t when = 0; // time() of the last game together
  };
  constexpr size_t kMaxRecent = 20;

  // A recent partner (or a player found by name) as the OpenPortroid server last told: online at `vip`.
  struct RecentStatus
  {
    bool online = false;
    uint32_t vip = 0;
  };

  // JOIN sent to a room's host (the players window's Open rooms): its game answers with an invite, which this
  // game takes without a question, or with JOINNO.
  struct PendingJoin
  {
    std::string host;
    Clock::time_point since;
    Clock::time_point next_send;
    int tries = 0;
    std::string error; // the host's refusal, as shown
  };
  constexpr auto kJoinWait = std::chrono::seconds(20);

  struct State
  {
    std::mutex mutex;
    SOCKET socket = INVALID_SOCKET;
    std::map<Address, Peer> peers;
    std::vector<Address> manual; // added in the players window
    std::vector<SentInvite> sent;
    std::vector<ReceivedInvite> received; // newest last
    bool have_accepted = false;
    ReceivedInvite accepted; // what XInviteGetAcceptedInfo answers
    Clock::time_point next_beacon;
    Clock::time_point next_sim_presence;
    bool window_open = false;
    // The game this player hosts on a lobby server in another process
    // (GAMEQ / GAME), when its own process runs none.
    ao2::ea::HostedGame remote_game;
    Clock::time_point remote_game_seen;
    // The players window's lists.
    std::vector<RecentPlayer> recent;
    bool recent_loaded = false;
    std::map<std::string, RecentStatus> recent_status; // by lower case name
    std::vector<std::string> found;                     // found by name in this session
    std::vector<ao2::ea::OpenGame> rooms;               // the server's open games
    bool rooms_known = false;
    std::map<Address, PendingJoin> joins;
    bool join_done = false; // a room's invite was taken: the window closes
    bool poller = false;    // the window's server questions run (Poll)
  };

  State &state()
  {
    static State s;
    return s;
  }

  std::atomic<bool> g_started{false};

  // The players window's words: English, or Russian with the game.
  const char *Tr(const char *english, const char *russian)
  {
    return ao2::lang::Russian() ? russian : english;
  }

  std::string Lower(std::string text)
  {
    for (char &c : text)
    {
      c = char(std::tolower(uint8_t(c)));
    }
    return text;
  }

  // An OpenPortroid or Steam player (a virtual address), not one on the LAN / VPN.
  bool IsVirtualAddress(uint32_t ip)
  {
    return ao2::opnet::IsVirtual(ip) || ao2::steam::IsVirtual(ip);
  }

  // The section the players window opens on: 0 players, 1 open rooms (kept between openings).
  int g_players_tab = 0;

  // ---------------------------------------------------------------------------
  // Recent partners: recent_players.txt in the user data folder, "name<TAB>time" a line, newest first.
  // ---------------------------------------------------------------------------

  std::filesystem::path RecentFile()
  {
    auto *runtime = rex::Runtime::instance();
    return runtime ? runtime->user_data_root() / "recent_players.txt" : std::filesystem::path();
  }

  // Under state().mutex.
  void LoadRecentLocked(State &st)
  {
    if (st.recent_loaded)
    {
      return;
    }
    st.recent_loaded = true;
    std::filesystem::path path = RecentFile();
    if (path.empty())
    {
      return;
    }
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line) && st.recent.size() < kMaxRecent)
    {
      if (!line.empty() && line.back() == '\r')
      {
        line.pop_back();
      }
      size_t tab = line.find('\t');
      RecentPlayer r;
      r.name = line.substr(0, tab);
      r.when = tab == std::string::npos ? 0 : std::atoll(line.c_str() + tab + 1);
      if (!r.name.empty())
      {
        st.recent.push_back(r);
      }
    }
  }

  void SaveRecentLocked(const State &st)
  {
    std::filesystem::path path = RecentFile();
    if (path.empty())
    {
      return;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::trunc);
    for (const RecentPlayer &r : st.recent)
    {
      out << r.name << '\t' << r.when << '\n';
    }
  }

  // `name` played with this player now: first in the list (written at once, at most every minute per name).
  void AddRecent(const std::string &name)
  {
    if (name.empty() || name == LocalName())
    {
      return;
    }
    auto &st = state();
    std::lock_guard lock(st.mutex);
    LoadRecentLocked(st);
    int64_t now = int64_t(std::time(nullptr));
    auto it = std::find_if(st.recent.begin(), st.recent.end(), [&](const RecentPlayer &r) { return Lower(r.name) == Lower(name); });
    if (it == st.recent.begin() && it != st.recent.end() && now - it->when < 60)
    {
      return;
    }
    if (it != st.recent.end())
    {
      st.recent.erase(it);
    }
    st.recent.insert(st.recent.begin(), {name, now});
    if (st.recent.size() > kMaxRecent)
    {
      st.recent.resize(kMaxRecent);
    }
    SaveRecentLocked(st);
    Log("recent partner: %s", name.c_str());
  }

  // This machine's simulation settings (SetSimSettings), under state().mutex.
  ao2::invite::SimSettings g_sim_own, g_sim_effective;

  // This game's id in its packets: its own broadcasts come back to it.
  const std::string &InstanceId()
  {
    static const std::string id = std::to_string(std::random_device{}()) + std::to_string(std::random_device{}());
    return id;
  }

  // The lobby server's address (the game's net_title_server_ip).
  bool ServerAddress(Address *out)
  {
    return ParseAddress(rex::cvar::GetFlagByName("net_title_server_ip"), out);
  }

  // The lobby game this player hosts: on this process's server, or as the
  // server's presence service last told (GAME).
  bool MyHostedGame(ao2::ea::HostedGame *out)
  {
    if (ao2::ea::FindHostedGame(LocalName(), out))
    {
      return true;
    }
    auto &st = state();
    std::lock_guard lock(st.mutex);
    if (st.remote_game.session_id && Clock::now() - st.remote_game_seen < std::chrono::seconds(12))
    {
      *out = st.remote_game;
      return true;
    }
    return false;
  }

  // -------------------------------------------------------------------------
  // Sending
  // -------------------------------------------------------------------------

  void SendTo(const Address &to, const std::string &packet)
  {
    SOCKET s = state().socket;
    if (s == INVALID_SOCKET)
    {
      return;
    }
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = to.ip;
    addr.sin_port = htons(to.port);
    sendto(s, packet.data(), int(packet.size()), 0, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
  }

  bool InNetworkGameNow()
  {
    const uint8_t *base = rex::Runtime::instance() ? rex::Runtime::instance()->virtual_membase() : nullptr;
    return base && ao2::coop::InNetworkGame(base);
  }

  // What this game is doing, for the other players' lists.
  Fields Presence()
  {
    ao2::ea::HostedGame game;
    bool hosting = MyHostedGame(&game);
    const uint8_t *base = rex::Runtime::instance() ? rex::Runtime::instance()->virtual_membase() : nullptr;
    std::string st = base && ao2::coop::InNetworkGame(base) ? "game" : hosting ? "lobby" : "menu";
    ao2::invite::SimSettings own, effective;
    {
      std::lock_guard lock(state().mutex);
      own = g_sim_own;
      effective = g_sim_effective;
    }
    return {{"name", LocalName()},
            {"iid", InstanceId()},
            {"hosting", hosting ? "1" : "0"},
            {"room", hosting ? (game.is_private ? "private" : "public") : ""},
            {"ch", hosting ? game.chapter : ""},
            {"pl", hosting ? std::to_string(std::max(1, game.players)) : "0"},
            {"state", st},
            {"sim_d", own.decouple ? "1" : "0"},
            {"sim_hz", std::to_string(own.sim_hz)},
            {"eff_d", effective.decouple ? "1" : "0"},
            {"eff_hz", std::to_string(effective.sim_hz)}};
  }

  void OnPacket(const Address &from, const std::string &type, const Fields &f);

  // The game this player hosts, for its Steam lobby (steam_net.cpp: a hosted
  // game gets one, its players and place count; none when it hosts nothing).
  void UpdateSteamLobby()
  {
    ao2::steam::Hosting steam;
    ao2::ea::HostedGame hosted;
    steam.session = InNetworkGameNow();
    steam.in_game = steam.session;
    if (MyHostedGame(&hosted))
    {
      steam.on = true;
      steam.is_private = hosted.is_private;
      steam.players = std::max(1, hosted.players);
      steam.max = std::max(2, hosted.max_players);
      steam.map = hosted.map;
      steam.self_xuid = hosted.host_xuid;
    }
    steam.name = LocalName();
    ao2::steam::SetHosting(steam);
  }

  // HELLO to the broadcast addresses, the configured and the known players.
  void Beacon()
  {
    auto &st = state();
    std::string packet = Build("HELLO", Presence());
    std::vector<Address> targets;
    for (uint32_t ip : BroadcastAddresses())
    {
      targets.push_back({ip, Port()});
    }
    for (const Address &a : ParseList(REXCVAR_GET(ao2_friends)))
    {
      targets.push_back(a);
    }
    for (const Address &a : ParseList(REXCVAR_GET(ao2_coop_host)))
    {
      targets.push_back(a);
    }
    // The OpenPortroid and Steam players this game knows.
    for (uint32_t ip : ao2::opnet::PeerAddresses())
    {
      targets.push_back({ip, Port()});
    }
    for (uint32_t ip : ao2::steam::PeerAddresses())
    {
      targets.push_back({ip, Port()});
    }
    {
      std::lock_guard lock(st.mutex);
      for (const Address &a : st.manual)
      {
        targets.push_back(a);
      }
      for (const auto &[a, p] : st.peers)
      {
        targets.push_back(a);
      }
    }
    std::sort(targets.begin(), targets.end());
    targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    for (const Address &a : targets)
    {
      SendTo(a, packet);
    }
    UpdateSteamLobby();
    // Our game on a lobby server in another process (its presence answers).
    ao2::ea::HostedGame local;
    Address server;
    if (ao2::ea::FindHostedGame(LocalName(), &local))
    {
    }
    else if (ao2::ea::TunnelActive())
    {
      // The OpenPortroid server: over HTTP, off this thread.
      static std::atomic<bool> asking{false};
      if (!asking.exchange(true))
      {
        std::thread([]() {
          std::string packet, type;
          Fields f;
          if (ao2::ea::TunnelGameQuery(LocalName(), &packet) && Parse(packet.data(), packet.size(), &type, &f) &&
              type == "GAME")
          {
            OnPacket({}, type, f);
          }
          asking = false;
        }).detach();
      }
    }
    else if (ServerAddress(&server))
    {
      SendTo(server, Build("GAMEQ", {{"name", LocalName()}, {"iid", InstanceId()}}));
    }
  }

  // -------------------------------------------------------------------------
  // Custom masks between the players' games (mask_locker.cpp)
  // -------------------------------------------------------------------------
  //
  // The game shows a partner's custom mask: its locker asks for the partner's
  // persona, and this player's locker asks the partner's game for it:
  //
  //   MLISTQ q                           -> MLIST q, n, f<i> = name|F or T|slot|size
  //   MGETQ  q, name, k (F / T), off, cnt -> cnt x MDAT q, name, k, off, d (base64)
  //                                         or MNO q (no such file any more)
  //
  // `off` counts chunks of kMaskChunk bytes. The asking game asks again from
  // the first chunk that did not arrive. A file is served as the last MLIST
  // listed it (the folder may change in between).

  constexpr size_t kMaskChunk = 900; // base64: 1200 characters, a packet stays under ~1300 bytes
  constexpr uint32_t kMaskBurst = 32;

  std::string Base64(const uint8_t *p, size_t n)
  {
    static const char kChars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3)
    {
      uint32_t v = uint32_t(p[i]) << 16 | (i + 1 < n ? uint32_t(p[i + 1]) << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
      out += kChars[v >> 18 & 63];
      out += kChars[v >> 12 & 63];
      out += i + 1 < n ? kChars[v >> 6 & 63] : '=';
      out += i + 2 < n ? kChars[v & 63] : '=';
    }
    return out;
  }

  bool Unbase64(const std::string &s, std::vector<char> *out)
  {
    auto value = [](char c) -> int {
      if (c >= 'A' && c <= 'Z')
        return c - 'A';
      if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
      if (c >= '0' && c <= '9')
        return c - '0' + 52;
      if (c == '+')
        return 62;
      if (c == '/')
        return 63;
      return -1;
    };
    if (s.size() % 4)
    {
      return false;
    }
    out->clear();
    for (size_t i = 0; i < s.size(); i += 4)
    {
      int v[4];
      int pad = 0;
      for (int j = 0; j < 4; ++j)
      {
        if (s[i + j] == '=' && i + 4 == s.size() && j >= 2)
        {
          v[j] = 0;
          ++pad;
        }
        else if ((v[j] = value(s[i + j])) < 0 || pad)
        {
          return false;
        }
      }
      uint32_t x = uint32_t(v[0]) << 18 | uint32_t(v[1]) << 12 | uint32_t(v[2]) << 6 | uint32_t(v[3]);
      out->push_back(char(x >> 16));
      if (pad < 2)
        out->push_back(char(x >> 8 & 255));
      if (pad < 1)
        out->push_back(char(x & 255));
    }
    return true;
  }

  // This player's files as its last MLIST listed them.
  struct MaskServe
  {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<const std::vector<char>>> files; // "<name>|F/T"
  };

  MaskServe &mask_serve()
  {
    static MaskServe s;
    return s;
  }

  // What this player's locker waits for.
  struct MaskFetch
  {
    std::string name;
    char kind = 'F';
    size_t size = 0;
    std::vector<std::vector<char>> chunks;
    std::vector<bool> have;
    size_t got = 0;
    bool gone = false; // MNO
  };

  struct MaskWait
  {
    std::mutex mutex;
    std::condition_variable cv;
    uint32_t next_q = 1;
    std::map<uint32_t, std::vector<ao2::invite::MaskInfo>> lists; // answered MLISTQ
    std::map<uint32_t, MaskFetch> fetches;
  };

  MaskWait &mask_wait()
  {
    static MaskWait w;
    return w;
  }

  // The player called `name` (as the lobby names it), most recently heard.
  bool PeerByName(const std::string &name, Address *out)
  {
    auto &st = state();
    std::lock_guard lock(st.mutex);
    const Peer *best = nullptr;
    for (const auto &[a, p] : st.peers)
    {
      if (_stricmp(p.name.c_str(), name.c_str()) == 0 && (!best || p.seen > best->seen))
      {
        best = &p;
      }
    }
    if (best)
    {
      *out = best->address;
    }
    return best != nullptr;
  }

  void OnMaskPacket(const Address &from, const std::string &type, const Fields &f)
  {
    std::string q = Get(f, "q");
    if (type == "MLISTQ")
    {
      auto files = ao2::masks::ReadOwn();
      Fields reply = {{"q", q}, {"n", std::to_string(files.size())}};
      {
        auto &s = mask_serve();
        std::lock_guard lock(s.mutex);
        if (s.files.size() > 40)
        {
          s.files.clear();
        }
        for (size_t i = 0; i < files.size(); ++i)
        {
          const auto &file = files[i];
          s.files[file.name + (file.thumb ? "|T" : "|F")] = file.bytes;
          reply.emplace_back("f" + std::to_string(i), file.name + (file.thumb ? "|T|" : "|F|") +
                                                         std::to_string(file.slot) + "|" +
                                                         std::to_string(file.bytes->size()));
        }
      }
      SendTo(from, Build("MLIST", reply));
      Log("masks: %zu listed for %s:%u", files.size() / 2, IpString(from.ip).c_str(), from.port);
    }
    else if (type == "MGETQ")
    {
      std::string key = Get(f, "name") + "|" + Get(f, "k");
      std::shared_ptr<const std::vector<char>> bytes;
      {
        auto &s = mask_serve();
        std::lock_guard lock(s.mutex);
        auto it = s.files.find(key);
        if (it != s.files.end())
        {
          bytes = it->second;
        }
      }
      if (!bytes)
      {
        SendTo(from, Build("MNO", {{"q", q}}));
        return;
      }
      uint32_t off = uint32_t(std::strtoul(Get(f, "off").c_str(), nullptr, 10));
      uint32_t cnt = (std::min)(kMaskBurst, uint32_t(std::strtoul(Get(f, "cnt").c_str(), nullptr, 10)));
      for (uint32_t i = off; i < off + cnt && size_t(i) * kMaskChunk < bytes->size(); ++i)
      {
        size_t at = size_t(i) * kMaskChunk, n = (std::min)(kMaskChunk, bytes->size() - at);
        SendTo(from, Build("MDAT", {{"q", q},
                                    {"name", Get(f, "name")},
                                    {"k", Get(f, "k")},
                                    {"off", std::to_string(i)},
                                    {"d", Base64(reinterpret_cast<const uint8_t *>(bytes->data()) + at, n)}}));
      }
    }
    else if (type == "MLIST")
    {
      std::vector<ao2::invite::MaskInfo> list;
      int n = std::atoi(Get(f, "n").c_str());
      for (int i = 0; i < n && i < 20; ++i)
      {
        // name|F/T|slot|size
        std::string e = Get(f, "f" + std::to_string(i));
        size_t a = e.find('|'), b = a == std::string::npos ? a : e.find('|', a + 1),
               c = b == std::string::npos ? b : e.find('|', b + 1);
        if (c == std::string::npos)
        {
          continue;
        }
        ao2::invite::MaskInfo m;
        m.name = e.substr(0, a);
        m.thumb = e.substr(a + 1, b - a - 1) == "T";
        m.slot = std::atoi(e.substr(b + 1, c - b - 1).c_str());
        m.size = size_t(std::strtoull(e.substr(c + 1).c_str(), nullptr, 10));
        bool safe = !m.name.empty() && m.name.size() < 64 &&
                    std::all_of(m.name.begin(), m.name.end(), [](char ch) { return std::isalnum((unsigned char)ch) || ch == '_'; });
        if (safe)
        {
          list.push_back(m);
        }
      }
      auto &w = mask_wait();
      std::lock_guard lock(w.mutex);
      w.lists[uint32_t(std::strtoul(q.c_str(), nullptr, 10))] = std::move(list);
      w.cv.notify_all();
    }
    else if (type == "MDAT" || type == "MNO")
    {
      auto &w = mask_wait();
      std::lock_guard lock(w.mutex);
      auto it = w.fetches.find(uint32_t(std::strtoul(q.c_str(), nullptr, 10)));
      if (it == w.fetches.end())
      {
        return;
      }
      MaskFetch &fe = it->second;
      if (type == "MNO")
      {
        fe.gone = true;
      }
      else
      {
        size_t off = size_t(std::strtoull(Get(f, "off").c_str(), nullptr, 10));
        std::vector<char> data;
        if (Get(f, "name") != fe.name || Get(f, "k") != std::string(1, fe.kind) || off >= fe.have.size() ||
            fe.have[off] || !Unbase64(Get(f, "d"), &data) ||
            data.size() != (std::min)(kMaskChunk, fe.size - off * kMaskChunk))
        {
          return;
        }
        fe.chunks[off] = std::move(data);
        fe.have[off] = true;
        ++fe.got;
      }
      w.cv.notify_all();
    }
  }

  // -------------------------------------------------------------------------
  // Receiving
  // -------------------------------------------------------------------------

  void ShowInviteNotice();
  void ShowAnswerNotice(const std::string &who, bool accepted);

  void Answer(const ReceivedInvite &inv, bool accept);
  bool Invite(const Address &to, const std::string &name, std::string *error);

  void OnPacket(const Address &from, const std::string &type, const Fields &f)
  {
    auto &st = state();
    auto now = Clock::now();
    if (type == "HELLO" || type == "HERE")
    {
      std::string name = Get(f, "name");
      if (name.empty())
      {
        return;
      }
      {
        std::lock_guard lock(st.mutex);
        Peer &p = st.peers[from];
        if (p.name.empty())
        {
          Log("found %s at %s:%u", name.c_str(), IpString(from.ip).c_str(), from.port);
        }
        p.address = from;
        p.name = name;
        p.state = Get(f, "state", "menu");
        p.hosting = Get(f, "hosting") == "1";
        p.room = Get(f, "room");
        p.chapter = Get(f, "ch");
        p.players = std::atoi(Get(f, "pl", "0").c_str());
        p.seen = now;
        Peer before = p;
        p.sim_known = !Get(f, "sim_hz").empty();
        p.sim_own = {Get(f, "sim_d") == "1", std::atoi(Get(f, "sim_hz", "60").c_str())};
        p.sim_effective = {Get(f, "eff_d") == "1", std::atoi(Get(f, "eff_hz", "60").c_str())};
        if (before.hosting != p.hosting || before.state != p.state || before.sim_known != p.sim_known ||
            !(before.sim_own == p.sim_own) || !(before.sim_effective == p.sim_effective))
        {
          Log("%s: %s%s, simulation %d / %d Hz, in effect %d / %d Hz", name.c_str(), p.state.c_str(),
              p.hosting ? ", hosting" : "", p.sim_own.decouple, p.sim_own.sim_hz, p.sim_effective.decouple,
              p.sim_effective.sim_hz);
        }
      }
      if (type == "HELLO")
      {
        SendTo(from, Build("HERE", Presence()));
      }
    }
    else if (type == "GAMEQ")
    {
      // A player of this process's lobby server asks for the game it hosts.
      ao2::ea::HostedGame game;
      if (ao2::ea::FindHostedGame(Get(f, "name"), &game))
      {
        char session[32], xuid[32];
        std::snprintf(session, sizeof(session), "%016llx", (unsigned long long)game.session_id);
        std::snprintf(xuid, sizeof(xuid), "%016llx", (unsigned long long)game.host_xuid);
        SendTo(from, Build("GAME", {{"gid", std::to_string(game.gid)},
                                    {"session", session},
                                    {"xnaddr", Hex(game.xnaddr)},
                                    {"xuid", xuid},
                                    {"private", game.is_private ? "1" : "0"},
                                    {"players", std::to_string(game.players)}}));
      }
    }
    else if (type == "GAME")
    {
      ao2::ea::HostedGame game;
      game.gid = uint32_t(std::strtoul(Get(f, "gid").c_str(), nullptr, 10));
      game.session_id = std::strtoull(Get(f, "session").c_str(), nullptr, 16);
      game.xnaddr = Unhex(Get(f, "xnaddr"));
      game.host_xuid = std::strtoull(Get(f, "xuid").c_str(), nullptr, 16);
      game.is_private = Get(f, "private") == "1";
      game.players = std::atoi(Get(f, "players", "1").c_str());
      if (game.session_id && game.xnaddr.size() == 36)
      {
        std::lock_guard lock(st.mutex);
        st.remote_game = game;
        st.remote_game_seen = now;
      }
    }
    else if (type == "JOIN")
    {
      // A player picked this player's room in its Open rooms: an invite, as INVITE would send it, when the game
      // is open and has a free seat.
      std::string name = Get(f, "name", "?");
      ao2::ea::HostedGame game;
      std::string why;
      if (!MyHostedGame(&game))
      {
        why = "nogame";
      }
      else if (game.is_private)
      {
        why = "private";
      }
      else if (game.players >= std::max(2, game.max_players))
      {
        why = "full";
      }
      std::string error;
      if (why.empty() && !Invite(from, name, &error))
      {
        why = "nogame";
      }
      Log("join request from %s (%s): %s", name.c_str(), IpString(from.ip).c_str(), why.empty() ? "invited" : why.c_str());
      if (!why.empty())
      {
        SendTo(from, Build("JOINNO", {{"reason", why}}));
      }
    }
    else if (type == "JOINNO")
    {
      std::string why = Get(f, "reason");
      std::lock_guard lock(st.mutex);
      for (auto &[addr, j] : st.joins)
      {
        if (addr.ip == from.ip)
        {
          j.error = why == "full"      ? Tr("THE ROOM IS FULL", "КОМНАТА ЗАНЯТА")
                    : why == "private" ? Tr("THE ROOM IS CLOSED", "КОМНАТА ЗАКРЫТА")
                                       : Tr("THE ROOM IS GONE", "КОМНАТЫ УЖЕ НЕТ");
        }
      }
    }
    else if (type == "INVITE")
    {
      uint32_t id = uint32_t(std::strtoul(Get(f, "id").c_str(), nullptr, 10));
      SendTo(from, Build("ACK", {{"id", std::to_string(id)}}));
      ReceivedInvite inv;
      inv.id = id;
      inv.from = from;
      inv.name = Get(f, "name", "?");
      inv.inviter_xuid = std::strtoull(Get(f, "xuid").c_str(), nullptr, 16);
      inv.session_id = std::strtoull(Get(f, "session").c_str(), nullptr, 16);
      inv.xnaddr = Unhex(Get(f, "xnaddr"));
      inv.is_private = Get(f, "private") == "1";
      // The inviter's lobby server; a loopback address means the inviter's
      // own PC (unless both run on this one).
      Address server;
      if (!ParseAddress(Get(f, "server"), &server) || (IsLoopback(server.ip) && !IsLoopback(from.ip)))
      {
        server.ip = from.ip;
      }
      // A Steam player's lobby server is reached only at its virtual address: the LAN address it names is
      // somewhere behind its router.
      if (ao2::steam::IsVirtual(from.ip) && !ao2::steam::IsVirtual(server.ip))
      {
        server.ip = from.ip;
      }
      inv.server_ip = IpString(server.ip);
      inv.server_text = Get(f, "server");
      inv.received = now;
      if (inv.xnaddr.size() != 36 || !inv.session_id)
      {
        Log("invite from %s without a session, ignored", inv.name.c_str());
        return;
      }
      // The inviter's XNADDR as this machine reaches it (ina, inaOnline and
      // abOnline[0..3], see ea_server.cpp RewriteXnAddr).
      for (int offset : {0, 4, 16})
      {
        std::memcpy(inv.xnaddr.data() + offset, &from.ip, 4);
      }
      {
        std::lock_guard lock(st.mutex);
        auto dup = std::find_if(st.received.begin(), st.received.end(),
                                [&](const ReceivedInvite &r) { return r.from == from && r.id == id; });
        if (dup != st.received.end())
        {
          return; // a resend
        }
        std::erase_if(st.received, [&](const ReceivedInvite &r) { return r.from == from; });
        st.received.push_back(inv);
      }
      Log("invite %u from %s (%s), session %016llx, server %s", id, inv.name.c_str(), IpString(from.ip).c_str(),
          (unsigned long long)inv.session_id, inv.server_ip.c_str());
      // This player asked to join that room (JOIN): no question.
      bool asked = false;
      {
        std::lock_guard lock(st.mutex);
        for (auto it = st.joins.begin(); it != st.joins.end(); ++it)
        {
          if (it->first.ip == from.ip && it->second.error.empty() && now - it->second.since < kJoinWait + std::chrono::seconds(10))
          {
            asked = true;
            st.joins.erase(it);
            st.join_done = true;
            break;
          }
        }
      }
      if (asked)
      {
        Log("the room of %s was joined here: accepted", inv.name.c_str());
        Answer(inv, true);
        return;
      }
      // This player entered the inviter's Steam lobby (the server list's Join, a friend's "Join game"): no
      // question.
      if (ao2::steam::TakeAutoAccept(from.ip))
      {
        Log("its Steam lobby was joined here: accepted");
        Answer(inv, true);
        return;
      }
      ShowInviteNotice();
    }
    else if (type == "SKIP")
    {
      // The partner skipped a movie (cutscene_skip.cpp decides whether this
      // game plays the same one).
      ao2::skip::RemoteRequest(uint32_t(std::strtoul(Get(f, "frame").c_str(), nullptr, 10)));
    }
    else if (type == "MLISTQ" || type == "MLIST" || type == "MGETQ" || type == "MDAT" || type == "MNO")
    {
      OnMaskPacket(from, type, f);
    }
    else if (type == "TELEPORT")
    {
      // The partner's debug teleport (coop_teleport.cpp), on a lockstep frame.
      ao2::coop::RemoteTeleport(uint32_t(std::strtoul(Get(f, "frame").c_str(), nullptr, 10)), Get(f, "to"),
                                Get(f, "move"));
    }
    else if (type == "RSD" || type == "RSS" || type == "RSN" || type == "RSX" || type == "RSB" || type == "RSA")
    {
      // The desync correction (coop_resync.cpp).
      ao2::coop::ResyncPacket(type, uint32_t(std::strtoul(Get(f, "frame").c_str(), nullptr, 10)), Get(f, "a"),
                              Get(f, "b"));
    }
    else if (type == "ACK" || type == "ANSWER")
    {
      uint32_t id = uint32_t(std::strtoul(Get(f, "id").c_str(), nullptr, 10));
      std::string who;
      SentState result = SentState::kDelivered;
      {
        std::lock_guard lock(st.mutex);
        for (SentInvite &s : st.sent)
        {
          if (s.id != id || !(s.to.ip == from.ip))
          {
            continue;
          }
          if (type == "ACK")
          {
            if (s.state == SentState::kSending)
            {
              s.state = SentState::kDelivered;
            }
          }
          else
          {
            s.state = Get(f, "accepted") == "1" ? SentState::kAccepted : SentState::kDeclined;
            s.since = Clock::now();
            result = s.state;
            who = s.name;
          }
        }
      }
      if (type == "ANSWER" && !who.empty())
      {
        Log("%s %s invite %u", who.c_str(), result == SentState::kAccepted ? "accepted" : "declined", id);
        ShowAnswerNotice(who, result == SentState::kAccepted);
      }
    }
  }

  // In a network game: the partner goes first in the recent partners (every 5 s). The partner is the player
  // whose invite this one took or who took this one's, else the one player in a game.
  void RecordPartner(Clock::time_point now)
  {
    static Clock::time_point next;
    if (now < next)
    {
      return;
    }
    next = now + std::chrono::seconds(5);
    if (!InNetworkGameNow())
    {
      return;
    }
    auto &st = state();
    std::string partner;
    {
      std::lock_guard lock(st.mutex);
      std::vector<std::string> playing;
      for (const auto &[a, p] : st.peers)
      {
        if (p.state == "game" && now - p.seen < std::chrono::seconds(6))
        {
          playing.push_back(p.name);
        }
      }
      auto in = [&](const std::string &n) { return std::find(playing.begin(), playing.end(), n) != playing.end(); };
      if (st.have_accepted && in(st.accepted.name))
      {
        partner = st.accepted.name;
      }
      for (const SentInvite &x : st.sent)
      {
        if (partner.empty() && x.state == SentState::kAccepted && in(x.name))
        {
          partner = x.name;
        }
      }
      if (partner.empty() && playing.size() == 1)
      {
        partner = playing[0];
      }
    }
    AddRecent(partner);
  }

  void Loop()
  {
    auto &st = state();
    char buf[2048];
    while (true)
    {
      auto now = Clock::now();
      bool beacon = false;
      bool sim_presence = false;
      std::vector<std::pair<Address, std::string>> resend;
      {
        std::lock_guard lock(st.mutex);
        if (now >= st.next_sim_presence)
        {
          sim_presence = true;
          st.next_sim_presence = now + std::chrono::seconds(1);
        }
        if (now >= st.next_beacon)
        {
          beacon = true;
          st.next_beacon = now + (st.window_open ? std::chrono::seconds(2) : std::chrono::seconds(8));
        }
        std::erase_if(st.peers, [&](const auto &kv) { return now - kv.second.seen > kPeerTimeout; });
        // JOIN again every second until the host answers (its invite or JOINNO), 20 s at most.
        for (auto &[addr, j] : st.joins)
        {
          if (j.error.empty() && now >= j.next_send && now - j.since < kJoinWait && j.tries < 20)
          {
            j.next_send = now + std::chrono::seconds(1);
            ++j.tries;
            resend.emplace_back(addr, Build("JOIN", {{"name", LocalName()}, {"iid", InstanceId()}}));
          }
        }
        std::erase_if(st.received, [&](const ReceivedInvite &r) { return now - r.received > kInviteLifetime; });
        for (SentInvite &s : st.sent)
        {
          if (s.state != SentState::kSending || now < s.next_send)
          {
            continue;
          }
          if (++s.tries > 8)
          {
            s.state = SentState::kFailed;
            Log("invite %u to %s: no answer", s.id, s.name.c_str());
            continue;
          }
          s.next_send = now + std::chrono::milliseconds(700);
          resend.emplace_back(s.to, s.packet);
        }
      }
      RecordPartner(now);
      if (beacon)
      {
        Beacon();
      }
      else if (sim_presence && InNetworkGameNow())
      {
        // The settings to the players already known (the partner).
        std::string packet = Build("HERE", Presence());
        std::vector<Address> targets;
        {
          std::lock_guard lock(st.mutex);
          for (const auto &[a, p] : st.peers)
          {
            targets.push_back(a);
          }
        }
        for (const Address &a : targets)
        {
          SendTo(a, packet);
        }
      }
      for (const auto &[to, packet] : resend)
      {
        SendTo(to, packet);
      }

      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(st.socket, &fds);
      timeval tv = {0, 250 * 1000};
      if (select(0, &fds, nullptr, nullptr, &tv) <= 0)
      {
        continue;
      }
      sockaddr_in from = {};
      int from_len = sizeof(from);
      int n = recvfrom(st.socket, buf, sizeof(buf), 0, reinterpret_cast<sockaddr *>(&from), &from_len);
      if (n <= 0)
      {
        continue; // WSAECONNRESET: ICMP unreachable from an earlier send
      }
      std::string type;
      Fields fields;
      if (!Parse(buf, size_t(n), &type, &fields))
      {
        continue;
      }
      Address a{from.sin_addr.s_addr, ntohs(from.sin_port)};
      if (Get(fields, "iid") == InstanceId())
      {
        continue; // our own broadcast
      }
      OnPacket(a, type, fields);
    }
  }

  // -------------------------------------------------------------------------
  // Actions
  // -------------------------------------------------------------------------

  // Invites the player at `to`; false (and why) when this game hosts nothing.
  bool Invite(const Address &to, const std::string &name, std::string *error)
  {
    ao2::ea::HostedGame game;
    if (!MyHostedGame(&game))
    {
      *error = "Сначала создайте игру: Campaign - Online Private (или Public) Co-op.";
      return false;
    }
    static std::mt19937 rng{std::random_device{}()};
    ao2::opnet::Connect(to.ip); // an OpenPortroid player: the way to it
    auto &st = state();
    SentInvite s;
    s.id = rng() % 1000000000u;
    s.to = to;
    s.name = name;
    char session[32], xuid[32];
    std::snprintf(session, sizeof(session), "%016llx", (unsigned long long)game.session_id);
    std::snprintf(xuid, sizeof(xuid), "%016llx", (unsigned long long)game.host_xuid);
    s.packet = Build("INVITE", {{"id", std::to_string(s.id)},
                                {"name", LocalName()},
                                {"xuid", xuid},
                                {"session", session},
                                {"xnaddr", Hex(game.xnaddr)},
                                {"private", game.is_private ? "1" : "0"},
                                {"server", ao2::ea::TunnelActive() ? rex::cvar::GetFlagByName("ao2_openportroid_server")
                                                                   : rex::cvar::GetFlagByName("net_title_server_ip")}});
    s.next_send = Clock::now();
    Log("inviting %s (%s:%u) to game %u, session %s", name.c_str(), IpString(to.ip).c_str(), to.port, game.gid,
        session);
    std::lock_guard lock(st.mutex);
    std::erase_if(st.sent, [&](const SentInvite &o) { return o.to == to; });
    st.sent.push_back(std::move(s));
    return true;
  }

  void Answer(const ReceivedInvite &inv, bool accept)
  {
    SendTo(inv.from, Build("ANSWER", {{"id", std::to_string(inv.id)}, {"accepted", accept ? "1" : "0"}}));
    auto &st = state();
    {
      std::lock_guard lock(st.mutex);
      std::erase_if(st.received, [&](const ReceivedInvite &r) { return r.from == inv.from && r.id == inv.id; });
      if (accept)
      {
        st.accepted = inv;
        st.have_accepted = true;
      }
    }
    ao2::menu::SetNotice(nullptr);
    if (!accept)
    {
      Log("declined invite %u from %s", inv.id, inv.name.c_str());
      return;
    }
    // The game must reach the inviter's EA server (Theater) to enter its game.
    std::string current = rex::cvar::GetFlagByName("net_title_server_ip");
    bool same_openportroid =
        ao2::ea::TunnelActive() && inv.server_text == rex::cvar::GetFlagByName("ao2_openportroid_server");
    if (!inv.server_ip.empty() && current != inv.server_ip && !same_openportroid)
    {
      rex::cvar::SetFlagByName("net_title_server_ip", inv.server_ip);
      rex::cvar::SetFlagByName("ao2_coop_host", inv.server_ip);
      Log("EA server: %s -> %s", current.c_str(), inv.server_ip.c_str());
    }
    Log("accepted invite %u from %s: XN_LIVE_INVITE_ACCEPTED", inv.id, inv.name.c_str());
    if (auto *ks = rex::system::kernel_state())
    {
      ks->BroadcastNotification(kInviteAccepted, 0);
    }
  }

  // -------------------------------------------------------------------------
  // Notices (no input, drawn over the picture in the game's look, ui_theme.h)
  // -------------------------------------------------------------------------

  // A notice's animation clock: ImGui time of its first frame. Shared, as
  // the notice's std::function is copied for each frame.
  struct NoticeClock
  {
    double start = -1.0;

    float Since()
    {
      double now = ImGui::GetTime();
      if (start < 0.0)
      {
        start = now;
      }
      return float(now - start);
    }
  };

  // The newest invite: slides down from the top until accepted / declined /
  // expired; the key accepts it.
  void ShowInviteNotice()
  {
    auto clock = std::make_shared<NoticeClock>();
    ao2::menu::SetNotice([clock]() {
      namespace ui = ao2::ui;
      using ui::FontKind;
      auto &st = state();
      std::string name;
      bool is_private = false;
      Clock::time_point received;
      {
        std::lock_guard lock(st.mutex);
        if (st.received.empty())
        {
          return false;
        }
        name = st.received.back().name;
        is_private = st.received.back().is_private;
        received = st.received.back().received;
      }
      float left = std::chrono::duration<float>(kInviteLifetime - (Clock::now() - received)).count();
      float lifetime = std::chrono::duration<float>(kInviteLifetime).count();

      ImDrawList *dl = ImGui::GetForegroundDrawList();
      const ImGuiViewport *vp = ImGui::GetMainViewport();
      float s = ui::Scale();
      float since = clock->Since();
      float now = float(ImGui::GetTime());
      float a = ui::Clamp01(since / 0.2f);
      float drop = ui::EaseOutBack(since / 0.5f);
      ImVec2 size(580.0f * s, 124.0f * s);
      float top = vp->Pos.y + vp->Size.y * 0.05f;
      ImVec2 mn(vp->Pos.x + (vp->Size.x - size.x) * 0.5f, top - (1.0f - drop) * (top - vp->Pos.y + size.y));
      ImVec2 mx(mn.x + size.x, mn.y + size.y);
      float pulse = 0.5f + 0.5f * std::sin(now * 4.0f);

      // A flat crimson card with a hairline frame that breathes, and a red bar on the left.
      dl->AddRectFilled(mn, mx, ui::Fade(ui::kPanel, 0.97f * a));
      dl->AddRect(mn, mx, ui::Fade(ui::kAccent, (0.25f + 0.40f * pulse) * a), 0.0f, ImDrawFlags_None, 1.0f * s);
      dl->AddRectFilled(mn, ImVec2(mn.x + 2.0f * s, mx.y), ui::Fade(ui::kAccent, a));

      // Sight: rings, ticks, a turning arc.
      ImVec2 c(mn.x + 54.0f * s, mn.y + size.y * 0.5f - 4.0f * s);
      float r = 24.0f * s;
      dl->AddCircle(c, r, ui::Fade(ui::kAccent, 0.5f * a), 32, 1.5f * s);
      float turn = now * 1.8f;
      dl->PathArcTo(c, r + 6.0f * s, turn, turn + 1.4f, 16);
      dl->PathStroke(ui::Fade(ui::kAccent, a), ImDrawFlags_None, 2.0f * s);
      dl->PathArcTo(c, r + 6.0f * s, turn + 3.14159f, turn + 4.54f, 16);
      dl->PathStroke(ui::Fade(ui::kAccent, a), ImDrawFlags_None, 2.0f * s);
      for (int i = 0; i < 4; ++i)
      {
        float ang = 1.5708f * float(i);
        ImVec2 dir(std::cos(ang), std::sin(ang));
        dl->AddLine(ImVec2(c.x + dir.x * r * 0.45f, c.y + dir.y * r * 0.45f),
                    ImVec2(c.x + dir.x * r * 0.85f, c.y + dir.y * r * 0.85f), ui::Fade(ui::kAccent, a), 2.0f * s);
      }
      dl->AddCircleFilled(c, (2.5f + 1.5f * pulse) * s, ui::Fade(ui::kAccentLight, a));

      float tx = mn.x + 100.0f * s;
      ui::Caps(dl, FontKind::kLabel, ImVec2(tx, mn.y + 13.0f * s), ui::Fade(ui::kMuted, a), "ВХОДЯЩЕЕ ПРИГЛАШЕНИЕ");
      char timer[16];
      int secs = std::max(int(left), 0);
      std::snprintf(timer, sizeof(timer), "%d:%02d", secs / 60, secs % 60);
      ImVec2 ts = ui::TextSize(FontKind::kSmall, timer);
      ui::Text(dl, FontKind::kSmall, ImVec2(mx.x - 14.0f * s - ts.x, mn.y + 14.0f * s), ui::Fade(ui::kMuted, a),
               timer);
      ui::Text(dl, FontKind::kHeading, ImVec2(tx, mn.y + 30.0f * s), ui::Fade(ui::kText, a), name.c_str());
      ui::Text(dl, FontKind::kSmall, ImVec2(tx, mn.y + 62.0f * s), ui::Fade(ui::kMuted, a),
               is_private ? "зовёт вас в приватную кооперативную игру" : "зовёт вас в кооперативную игру");

      float kx = tx, ky = mn.y + 86.0f * s, kh = 22.0f * s;
      auto hint = [&](const std::string &key, const char *text) {
        if (key.empty())
        {
          return;
        }
        kx += ui::KeyCap(dl, ImVec2(kx, ky), kh, key.c_str(), a) + 8.0f * s;
        ui::Caps(dl, FontKind::kLabel, ImVec2(kx, ky + (kh - ui::FontSize(FontKind::kLabel)) * 0.5f - 1.0f * s),
                 ui::Fade(ui::kText, a), text);
        kx += ui::CapsSize(FontKind::kLabel, text).x + 22.0f * s;
      };
      hint(REXCVAR_GET(ao2_invite_accept_key), "ПРИНЯТЬ");
      hint(REXCVAR_GET(ao2_players_key), "СПИСОК / ОТКЛОНИТЬ");

      float frac = ui::Clamp01(left / lifetime);
      ImVec2 bar(mn.x + 2.0f * s, mx.y - 2.0f * s);
      dl->AddRectFilled(bar, mx, ui::Fade(ui::kWhite, 0.08f * a));
      dl->AddRectFilled(bar, ImVec2(bar.x + (mx.x - bar.x) * frac, mx.y), ui::Fade(ui::kAccent, 0.9f * a));
      return true;
    });
  }

  // The answer to an invite this game sent: a short notice.
  void ShowAnswerNotice(const std::string &who, bool accepted)
  {
    constexpr float kLife = 6.0f, kOut = 0.35f;
    auto clock = std::make_shared<NoticeClock>();
    ao2::menu::SetNotice([clock, who, accepted]() {
      namespace ui = ao2::ui;
      using ui::FontKind;
      float since = clock->Since();
      if (since > kLife)
      {
        return false;
      }
      ImDrawList *dl = ImGui::GetForegroundDrawList();
      const ImGuiViewport *vp = ImGui::GetMainViewport();
      float s = ui::Scale();
      float in = ui::EaseOutBack(since / 0.45f);
      float out = ui::EaseOutCubic((since - (kLife - kOut)) / kOut);
      float a = ui::Clamp01(since / 0.2f) * (1.0f - out);
      ImU32 accent = accepted ? ui::kGreen : ui::kRed;
      ImVec2 size(480.0f * s, 74.0f * s);
      float top = vp->Pos.y + vp->Size.y * 0.05f;
      float hidden = top - vp->Pos.y + size.y;
      ImVec2 mn(vp->Pos.x + (vp->Size.x - size.x) * 0.5f, top - (1.0f - in) * hidden - out * 30.0f * s);
      ImVec2 mx(mn.x + size.x, mn.y + size.y);

      dl->AddRectFilled(mn, mx, ui::Fade(ui::kPanel, 0.97f * a));
      dl->AddRect(mn, mx, ui::Fade(accent, 0.45f * a), 0.0f, ImDrawFlags_None, 1.0f * s);
      dl->AddRectFilled(mn, ImVec2(mn.x + 2.0f * s, mx.y), ui::Fade(accent, a));

      ImVec2 c(mn.x + 44.0f * s, mn.y + size.y * 0.5f);
      // The icon pops in, then a ring spreads out once.
      float pop = ui::EaseOutBack((since - 0.15f) / 0.4f);
      dl->AddCircleFilled(c, 20.0f * s * pop, ui::Fade(accent, 0.18f * a));
      float ring = ui::Clamp01((since - 0.2f) / 0.8f);
      dl->AddCircle(c, (20.0f + 18.0f * ring) * s, ui::Fade(accent, (1.0f - ring) * 0.7f * a), 32, 2.0f * s);
      if (accepted)
      {
        ui::Check(dl, c, 20.0f * s * pop, 3.0f * s, ui::Fade(accent, a));
      }
      else
      {
        ui::Cross(dl, c, 20.0f * s * pop, 3.0f * s, ui::Fade(accent, a));
      }

      float tx = mn.x + 80.0f * s;
      ui::Text(dl, FontKind::kHeading, ImVec2(tx, mn.y + 10.0f * s), ui::Fade(ui::kText, a), who.c_str());
      ui::Text(dl, FontKind::kSmall, ImVec2(tx, mn.y + 44.0f * s), ui::Fade(accepted ? ui::kText : ui::kMuted, a),
               accepted ? "ПРИНЯЛ ПРИГЛАШЕНИЕ  ·  ПОДКЛЮЧАЕТСЯ" : "ОТКЛОНИЛ ПРИГЛАШЕНИЕ");
      return true;
    });
  }

  const char *StateText(const std::string &s)
  {
    return s == "game" ? Tr("in a game", "в игре") : s == "lobby" ? Tr("in a lobby", "в лобби") : Tr("in the menu", "в меню");
  }

  // While the players window is open (OpenPortroid): the open rooms every 4 s, the recent partners' state
  // every 15 s; a recent partner online is reached (its game then answers HELLO with its state).
  void Poll()
  {
    auto &st = state();
    Clock::time_point next_recent;
    while (true)
    {
      std::vector<std::string> names;
      bool ask_recent = false;
      {
        std::lock_guard lock(st.mutex);
        if (!st.window_open)
        {
          st.poller = false;
          return;
        }
        LoadRecentLocked(st);
        if (Clock::now() >= next_recent)
        {
          ask_recent = true;
          next_recent = Clock::now() + std::chrono::seconds(15);
          for (const RecentPlayer &r : st.recent)
          {
            if (names.size() < 12)
            {
              names.push_back(r.name);
            }
          }
        }
      }
      if (ao2::ea::TunnelActive())
      {
        std::vector<ao2::ea::OpenGame> rooms;
        bool ok = ao2::ea::TunnelListGames(&rooms);
        {
          std::lock_guard lock(st.mutex);
          if (ok)
          {
            st.rooms = std::move(rooms);
            st.rooms_known = true;
          }
        }
        if (ask_recent)
        {
          for (const std::string &name : names)
          {
            uint32_t vip = 0;
            std::string result = ao2::ea::TunnelFindPlayer(name, &vip);
            if (result == "error")
            {
              continue;
            }
            bool online = result == "online" && vip;
            if (online)
            {
              ao2::opnet::Connect(vip);
            }
            std::lock_guard lock(st.mutex);
            st.recent_status[Lower(name)] = {online, vip};
            Address addr{vip, Port()};
            if (online && std::find(st.manual.begin(), st.manual.end(), addr) == st.manual.end())
            {
              st.manual.push_back(addr);
              st.next_beacon = Clock::now();
            }
          }
        }
      }
      for (int i = 0; i < 40; ++i)
      {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::lock_guard lock(st.mutex);
        if (!st.window_open)
        {
          break;
        }
      }
    }
  }

  // JOIN to a room's host: on the LAN at its presence end, on the OpenPortroid server through its name.
  void JoinRoom(const std::string &host, bool lan, const Address &at, uint32_t vip = 0)
  {
    auto &st = state();
    auto start = [&st, host](const Address &to) {
      std::lock_guard lock(st.mutex);
      std::erase_if(st.joins, [&](const auto &kv) { return Lower(kv.second.host) == Lower(host); });
      PendingJoin j;
      j.host = host;
      j.since = Clock::now();
      j.next_send = Clock::now();
      st.joins[to] = j;
    };
    Log("joining the room of %s", host.c_str());
    if (lan)
    {
      start(at);
      return;
    }
    if (ao2::opnet::IsVirtual(vip))
    {
      // The server gave the host's address with the room.
      ao2::opnet::Connect(vip);
      start(Address{vip, Port()});
      return;
    }
    {
      // Shown as waiting at once; the address comes from the server.
      std::lock_guard lock(st.mutex);
      std::erase_if(st.joins, [&](const auto &kv) { return Lower(kv.second.host) == Lower(host); });
      PendingJoin j;
      j.host = host;
      j.since = Clock::now();
      j.next_send = Clock::now() + std::chrono::hours(1); // not sent until the address is known
      st.joins[Address{0, 0}] = j;
    }
    std::thread([host, start]() {
      uint32_t vip = 0;
      std::string result = ao2::ea::TunnelFindPlayer(host, &vip);
      auto &st = state();
      {
        std::lock_guard lock(st.mutex);
        st.joins.erase(Address{0, 0});
      }
      if (result != "online" || !vip)
      {
        std::lock_guard lock(st.mutex);
        PendingJoin j;
        j.host = host;
        j.since = Clock::now();
        j.error = Tr("THE HOST IS OFFLINE", "ХОЗЯИН НЕ В СЕТИ");
        st.joins[Address{0, 1}] = j;
        return;
      }
      ao2::opnet::Connect(vip);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      start(Address{vip, Port()});
    }).detach();
  }


  namespace ui = ao2::ui;
  using ui::FontKind;

  // "01_02" -> "Chapter 1"
  std::string ChapterText(const std::string &chapter)
  {
    int n = chapter.size() >= 2 ? std::atoi(chapter.substr(0, 2).c_str()) : 0;
    char out[48];
    if (n > 0)
    {
      std::snprintf(out, sizeof(out), Tr("Chapter %d", "Глава %d"), n);
    }
    else
    {
      std::snprintf(out, sizeof(out), "%s", Tr("Campaign", "Кампания"));
    }
    return out;
  }

  // "3 days ago" for a time in the recent list.
  std::string AgoText(int64_t when)
  {
    int64_t d = std::max<int64_t>(0, int64_t(std::time(nullptr)) - when);
    char out[64];
    if (d < 3600)
    {
      std::snprintf(out, sizeof(out), "%s", Tr("played today", "играли сегодня"));
    }
    else if (d < 86400)
    {
      std::snprintf(out, sizeof(out), Tr("played %lld h ago", "играли %lld ч назад"), (long long)(d / 3600));
    }
    else
    {
      std::snprintf(out, sizeof(out), Tr("played %lld d ago", "играли %lld дн. назад"), (long long)(d / 86400));
    }
    return out;
  }

  // The players window (UI thread, inside an ImGui frame): a full screen overlay in the look of the F1 menu
  // (debug_menu.cpp): the game darkened, a rounded sheet with a sheen, the title, two sections as a segmented
  // track (Players / Open rooms), the content in rounded groups of rows, the keys under the sheet. Each section
  // starts with three steps that say how to use it.
  //
  // Players: invites to this player, this player's game (its two seats), the players on the LAN / VPN (found by
  // themselves), the recent partners (kept in recent_players.txt, asked for on the OpenPortroid server) and a
  // search by name or address. Other OpenPortroid players never show: only those this player played with or
  // looked for.
  // Open rooms: the public games of the OpenPortroid server (/ao2/games) and of the LAN; JOIN asks the host's
  // game, which sends an invite that this game takes without a question (JoinRoom).
  struct PlayersWindow
  {
    static constexpr float kOpenTime = 0.3f;
    static constexpr float kCloseTime = 0.18f;

    char address[64] = {};
    std::string error;
    std::string note; // a good result (a player found by name)
    // A player looked up by name on the OpenPortroid server (off the UI thread).
    struct NameSearch
    {
      std::mutex mutex;
      bool busy = false;
      bool done = false;
      std::string name, result;
      uint32_t vip = 0;
    };
    std::shared_ptr<NameSearch> search = std::make_shared<NameSearch>();
    double opened = -1.0;
    double closing = -1.0;
    double tab_changed = 0.0;
    int tab_dir = 1;
    float mark_x = -1.0f, mark_w = -1.0f;
    std::map<std::string, double> row_shown; // when each row came in
    std::map<std::string, double> row_flash; // when that player was invited
    std::atomic<bool> close_requested = false; // the players key, from any thread

    void BeginClose()
    {
      if (closing < 0.0)
      {
        closing = ImGui::GetTime();
      }
    }

    void SetTab(int to, double now)
    {
      if (to == g_players_tab)
      {
        return;
      }
      tab_dir = to > g_players_tab ? 1 : -1;
      g_players_tab = to;
      tab_changed = now;
    }

    // --- Pieces in the F1 menu's look ------------------------------------------

    static float Eased(const std::string &id, bool on, float speed = 14.0f)
    {
      float &h = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID(id.c_str()), 0.0f);
      h = ui::Approach(h, on ? 1.0f : 0.0f, speed);
      return h;
    }

    // A section's caption (and count) over its group; returns the y under it.
    static float Caption(ImDrawList *dl, float x, float y, const char *label, int count, float a)
    {
      float s = ui::Scale();
      ui::Caps(dl, FontKind::kLabel, ImVec2(x + 4.0f * s, y), ui::Fade(ui::kMuted, a), label);
      if (count > 0)
      {
        std::string n = std::to_string(count);
        float lx = x + 4.0f * s + ui::CapsSize(FontKind::kLabel, label).x + 8.0f * s;
        ui::Caps(dl, FontKind::kLabel, ImVec2(lx, y), ui::Fade(ui::kAccentLight, a), n.c_str());
      }
      return y + ui::FontSize(FontKind::kLabel) + 12.0f * s;
    }

    // The rounded back that `rows` rows of `row_h` share, with hairlines between them.
    static void Group(ImDrawList *dl, float x0, float x1, float y, int rows, float row_h, float a)
    {
      float s = ui::Scale();
      ImVec2 mn(x0, y), mx(x1, y + row_h * float(rows));
      float gr = 16.0f * s;
      dl->AddRectFilled(mn, mx, ui::Fade(ui::kWhite, 0.035f * a), gr);
      dl->AddRect(mn, mx, ui::Fade(ui::kWhite, 0.07f * a), gr, ImDrawFlags_None, 1.0f * s);
      for (int i = 1; i < rows; ++i)
      {
        float ly = y + row_h * float(i);
        dl->AddLine(ImVec2(x0 + 20.0f * s, ly), ImVec2(x1 - 20.0f * s, ly), ui::Fade(ui::kWhite, 0.07f * a), 1.0f * s);
      }
    }

    // A row's hover lift; true when hovered.
    static bool RowHover(ImDrawList *dl, const std::string &id, ImVec2 mn, ImVec2 mx, bool live, float a)
    {
      float s = ui::Scale();
      bool hovered = live && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(mn, mx);
      float h = Eased("hover" + id, hovered);
      if (h > 0.01f)
      {
        dl->AddRectFilled(ImVec2(mn.x + 4.0f * s, mn.y + 4.0f * s), ImVec2(mx.x - 4.0f * s, mx.y - 4.0f * s),
                          ui::Fade(ui::kWhite, 0.05f * h * a), 12.0f * s);
      }
      return hovered;
    }

    // A player's dot: green in a game, light red in a lobby, grey in the menu / offline; a ring pulses when
    // that player hosts a game.
    static void Dot(ImDrawList *dl, ImVec2 c, ImU32 col, bool ring, float pulse, float a)
    {
      float s = ui::Scale();
      dl->AddCircleFilled(c, 4.5f * s, ui::Fade(col, a));
      if (ring)
      {
        dl->AddCircle(c, (4.5f + 4.0f * pulse) * s, ui::Fade(col, (1.0f - pulse) * a), 16, 1.0f * s);
      }
    }

    // Capitals right aligned at `right`, centred on `mid`.
    static void RightCaps(ImDrawList *dl, const char *text, ImU32 col, float right, float mid, float a)
    {
      ImVec2 ts = ui::CapsSize(FontKind::kLabel, text);
      ui::Caps(dl, FontKind::kLabel, ImVec2(right - ts.x, mid - ts.y * 0.5f), ui::Fade(col, a), text);
    }

    // How to use the section: a rounded card with numbered steps; returns the y under it.
    static float Steps(ImDrawList *dl, float x0, float x1, float y, const char *title,
                       std::initializer_list<const char *> steps, float a)
    {
      float s = ui::Scale();
      float pad = 20.0f * s, num = 24.0f * s;
      float text_x = x0 + pad + num + 14.0f * s;
      float text_w = x1 - pad - text_x;
      ImFont *font = ui::Font(FontKind::kBody);
      float fs = ui::FontSize(FontKind::kBody);
      float h = pad + ui::FontSize(FontKind::kLabel) + 14.0f * s;
      std::vector<float> heights;
      for (const char *step : steps)
      {
        float th = std::max(num, font->CalcTextSizeA(fs, FLT_MAX, text_w, step).y);
        heights.push_back(th);
        h += th + 10.0f * s;
      }
      h += pad - 10.0f * s;
      ImVec2 mn(x0, y), mx(x1, y + h);
      float gr = 16.0f * s;
      dl->AddRectFilled(mn, mx, ui::Fade(ui::kAccent, 0.07f * a), gr);
      dl->AddRect(mn, mx, ui::Fade(ui::kAccent, 0.30f * a), gr, ImDrawFlags_None, 1.0f * s);
      float cy = y + pad;
      ui::Caps(dl, FontKind::kLabel, ImVec2(x0 + pad, cy), ui::Fade(ui::kAccentLight, a), title);
      cy += ui::FontSize(FontKind::kLabel) + 14.0f * s;
      int i = 0;
      for (const char *step : steps)
      {
        ImVec2 c(x0 + pad + num * 0.5f, cy + num * 0.5f);
        dl->AddCircleFilled(c, num * 0.5f, ui::Fade(ui::kAccent, a));
        char n[4];
        std::snprintf(n, sizeof(n), "%d", i + 1);
        ImVec2 ns = ui::TextSize(FontKind::kSmall, n);
        ui::Text(dl, FontKind::kSmall, ImVec2(c.x - ns.x * 0.5f, c.y - ns.y * 0.5f - 1.0f * s), ui::Fade(ui::kOnAccent, a), n);
        float ty = cy + (num - fs) * 0.5f - 1.0f * s;
        dl->AddText(font, fs, ImVec2(std::floor(text_x), std::floor(std::min(ty, cy))), ui::Fade(ui::kText, a), step,
                    nullptr, text_w);
        cy += heights[size_t(i)] + 10.0f * s;
        ++i;
      }
      return y + h + 26.0f * s;
    }

    // One line of small print; returns the y under it.
    static float Small(ImDrawList *dl, float x0, float x1, float y, ImU32 col, const char *text, float a)
    {
      ImFont *font = ui::Font(FontKind::kSmall);
      float fs = ui::FontSize(FontKind::kSmall);
      float w = x1 - x0;
      dl->AddText(font, fs, ImVec2(std::floor(x0), std::floor(y)), ui::Fade(col, a), text, nullptr, w);
      return y + font->CalcTextSizeA(fs, FLT_MAX, w, text).y;
    }

    // --- The invite button and its state, right in a row -------------------------

    void InviteControls(const Address &to, const std::string &name, const std::string &key, ImVec2 mn, ImVec2 mx,
                        bool hosting, int players, const std::vector<SentInvite> &sent, bool live, float ra,
                        double now)
    {
      float s = ui::Scale();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      auto si = std::find_if(sent.begin(), sent.end(), [&](const SentInvite &x) { return x.to == to; });
      SentState state = si != sent.end() ? si->state : SentState::kFailed;
      bool have = si != sent.end();
      // Not joined 15 s after the invite (no reply, or accepted without the game coming in): it can be sent again.
      bool stale = have && Clock::now() - si->since > kReinviteAfter &&
                   (state == SentState::kSending || state == SentState::kDelivered ||
                    (state == SentState::kAccepted && players < 2));
      float bw = 180.0f * s, bh = 36.0f * s;
      float mid = (mn.y + mx.y) * 0.5f;
      ImVec2 bp(mx.x - 14.0f * s - bw, mid - bh * 0.5f);
      if (have && !stale && (state == SentState::kSending || state == SentState::kDelivered))
      {
        ui::Spinner(dl, ImVec2(mx.x - 30.0f * s, mid), 8.0f * s, 2.5f * s, ui::Fade(ui::kAccent, ra));
        RightCaps(dl, state == SentState::kSending ? Tr("SENDING", "ОТПРАВКА") : Tr("WAITING FOR AN ANSWER", "ЖДЁМ ОТВЕТА"),
                  ui::kText, mx.x - 48.0f * s, mid, ra);
        return;
      }
      if (have && !stale && state == SentState::kAccepted)
      {
        ui::Check(dl, ImVec2(mx.x - 30.0f * s, mid), 16.0f * s, 2.5f * s, ui::Fade(ui::kGreen, ra));
        RightCaps(dl, Tr("ACCEPTED", "ПРИНЯЛ"), ui::kGreen, mx.x - 48.0f * s, mid, ra);
        return;
      }
      if (have)
      {
        RightCaps(dl,
                  state == SentState::kDeclined   ? Tr("DECLINED", "ОТКЛОНИЛ")
                  : state == SentState::kAccepted ? Tr("DID NOT JOIN", "НЕ ЗАШЁЛ")
                                                  : Tr("NOT DELIVERED", "НЕ ДОШЛО"),
                  state == SentState::kDeclined ? ui::kRed : ui::kMuted, bp.x - 14.0f * s, mid, ra);
      }
      if (ui::Button(("invite" + key).c_str(), bp, ImVec2(bw, bh),
                     have ? Tr("AGAIN", "ЕЩЁ РАЗ") : Tr("INVITE", "ПРИГЛАСИТЬ"), ui::ButtonStyle::kPrimary,
                     hosting && live, ra))
      {
        error.clear();
        if (Invite(to, name, &error))
        {
          row_flash[key] = now;
        }
      }
    }

    // --- The window --------------------------------------------------------------

    bool Draw()
    {
      auto &st = state();
      ImGuiIO &io = ImGui::GetIO();
      double now = ImGui::GetTime();
      if (opened < 0.0)
      {
        opened = now;
        tab_changed = now;
      }
      float a = ui::EaseOutCubic(float(now - opened) / kOpenTime);
      if (closing >= 0.0)
      {
        float c = float(now - closing) / kCloseTime;
        if (c >= 1.0f)
        {
          std::lock_guard lock(st.mutex);
          st.window_open = false;
          return false;
        }
        a *= 1.0f - ui::EaseOutCubic(c);
      }
      bool live = closing < 0.0;
      float s = ui::Scale();
      float pulse = 0.5f + 0.5f * std::sin(float(now) * 4.0f);

      ao2::ea::HostedGame game;
      bool hosting = MyHostedGame(&game);
      bool in_game = InNetworkGameNow();
      std::vector<ReceivedInvite> received;
      std::vector<Peer> peers;
      std::vector<SentInvite> sent;
      std::vector<RecentPlayer> recent;
      std::map<std::string, RecentStatus> recent_status;
      std::vector<std::string> found;
      std::vector<ao2::ea::OpenGame> op_rooms;
      bool rooms_known = false;
      std::map<Address, PendingJoin> joins;
      bool joined = false;
      {
        std::lock_guard lock(st.mutex);
        received = st.received;
        for (const auto &[addr, p] : st.peers)
        {
          peers.push_back(p);
        }
        sent = st.sent;
        recent = st.recent;
        recent_status = st.recent_status;
        found = st.found;
        op_rooms = st.rooms;
        rooms_known = st.rooms_known;
        joins = st.joins;
        joined = st.join_done;
        st.join_done = false;
      }
      if (joined && live)
      {
        BeginClose(); // the host's invite came and was taken: the game goes to its lobby
      }
      std::sort(peers.begin(), peers.end(), [](const Peer &x, const Peer &y) { return x.name < y.name; });
      bool by_name = ao2::ea::TunnelActive();

      // Who goes where. The LAN / VPN: players at a real address. The OpenPortroid players (virtual addresses)
      // only as recent partners or as found by name.
      std::vector<Peer> lan;
      std::map<std::string, Peer> online_by_name; // lower case
      for (const Peer &p : peers)
      {
        if (IsVirtualAddress(p.address.ip))
        {
          online_by_name[Lower(p.name)] = p;
        }
        else
        {
          lan.push_back(p);
        }
      }
      std::vector<std::string> found_only;
      for (const std::string &n : found)
      {
        bool in_recent = std::any_of(recent.begin(), recent.end(), [&](const RecentPlayer &r) { return Lower(r.name) == Lower(n); });
        bool on_lan = std::any_of(lan.begin(), lan.end(), [&](const Peer &p) { return Lower(p.name) == Lower(n); });
        if (!in_recent && !on_lan)
        {
          found_only.push_back(n);
        }
      }
      // The rooms: the server's and the LAN's public games, not this player's own.
      struct Room
      {
        std::string host;
        std::string chapter;
        int players = 1, max_players = 2;
        bool lan = false;
        Address address; // the LAN host's presence end
        uint32_t vip = 0; // an OpenPortroid host's address
      };
      std::vector<Room> rooms;
      for (const auto &g : op_rooms)
      {
        if (Lower(g.host) != Lower(LocalName()))
        {
          rooms.push_back({g.host, g.chapter, g.players, g.max_players, false, {}, g.vip});
        }
      }
      for (const Peer &p : lan)
      {
        if (p.hosting && p.room == "public" && p.players < 2 && p.state != "game" &&
            std::none_of(rooms.begin(), rooms.end(), [&](const Room &r) { return Lower(r.host) == Lower(p.name); }))
        {
          rooms.push_back({p.name, p.chapter, std::max(1, p.players), 2, true, p.address, 0});
        }
      }
      int players_count = int(lan.size()) + int(found_only.size());
      for (const RecentPlayer &r : recent)
      {
        auto rs = recent_status.find(Lower(r.name));
        bool on_lan = std::any_of(lan.begin(), lan.end(), [&](const Peer &p) { return Lower(p.name) == Lower(r.name); });
        if (!on_lan && (online_by_name.count(Lower(r.name)) || (rs != recent_status.end() && rs->second.online)))
        {
          ++players_count;
        }
      }

      const ImGuiViewport *vp = ImGui::GetMainViewport();
      ImGui::SetNextWindowPos(vp->Pos);
      ImGui::SetNextWindowSize(vp->Size);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
      ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
      ImGui::Begin("##players", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
      ImGui::PopStyleVar(2);
      if (live && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || close_requested))
      {
        BeginClose();
      }
      if (live && !io.WantTextInput)
      {
        if (ImGui::IsKeyPressed(ImGuiKey_1, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad1, false))
        {
          SetTab(0, now);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_2, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad2, false))
        {
          SetTab(1, now);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Tab, false))
        {
          SetTab(1 - g_players_tab, now);
        }
      }
      ImDrawList *dl = ImGui::GetWindowDrawList();

      // --- Backdrop: the game darkened behind (as F1) ---
      {
        ImVec2 p0 = vp->Pos, p1(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
        float band = vp->Size.y * 0.32f;
        dl->AddRectFilled(p0, p1, ui::Fade(ui::kInk, 0.62f * a));
        ImU32 edge = ui::Fade(ui::kInk, 0.34f * a), none = ui::Fade(ui::kInk, 0.0f);
        dl->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + band), edge, edge, none, none);
        dl->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - band), p1, none, none, edge, edge);
      }

      // --- The sheet ---
      const float pad = 32.0f * s, gap = 14.0f * s, keys_h = 28.0f * s;
      const float pw = std::min(1480.0f * s, vp->Size.x - 80.0f * s);
      const float ph = std::min(880.0f * s, vp->Size.y - 48.0f * s - keys_h - gap);
      ImVec2 center = vp->GetCenter();
      float rest_top = center.y - (ph + gap + keys_h) * 0.5f;
      float x0 = center.x - pw * 0.5f, y0 = rest_top + (1.0f - a) * 30.0f * s;
      float x1 = x0 + pw, y1 = y0 + ph;
      float cx0 = x0 + pad, cx1 = x1 - pad;
      float r = 24.0f * s;
      for (int k = 1; k <= 12; ++k)
      {
        float o = float(k) * 2.0f * s;
        dl->AddRect(ImVec2(x0 - o, y0 - o + 6.0f * s), ImVec2(x1 + o, y1 + o + 6.0f * s),
                    ui::Fade(ui::kInk, 0.05f * (1.0f - float(k) / 13.0f) * a), r + o, ImDrawFlags_None, 2.0f * s);
      }
      dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ui::Fade(ui::kPanel, 0.96f * a), r);
      constexpr int kSheenLayers = 24;
      for (int k = 1; k <= kSheenLayers; ++k)
      {
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + r + (150.0f * s - r) * float(k) / float(kSheenLayers)),
                          ui::Fade(ui::kAccent, 0.05f * a / float(kSheenLayers)), r, ImDrawFlags_RoundCornersTop);
      }
      dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), ui::Fade(ui::kWhite, 0.12f * a), r, ImDrawFlags_None, 1.0f * s);

      // --- Header: the kicker, the section's name, this player's game ---
      int tab = g_players_tab;
      float y = y0 + 26.0f * s;
      ui::Caps(dl, FontKind::kLabel, ImVec2(cx0, y), ui::Fade(ui::kMuted, a),
               Tr("ARMY OF TWO: THE 40TH DAY  ·  CO-OP", "ARMY OF TWO: THE 40TH DAY  ·  КООП"));
      {
        std::string status;
        ImU32 dot = ui::kMuted;
        if (in_game)
        {
          status = Tr("IN A CO-OP GAME", "В КООПЕРАТИВНОЙ ИГРЕ");
          dot = ui::kGreen;
        }
        else if (hosting)
        {
          char buf[96];
          std::snprintf(buf, sizeof(buf), "%s  ·  %d/2",
                        game.is_private ? Tr("YOUR GAME: PRIVATE", "ВАША ИГРА: ЗАКРЫТАЯ") : Tr("YOUR GAME: OPEN", "ВАША ИГРА: ОТКРЫТАЯ"),
                        std::max(1, game.players));
          status = buf;
          dot = ui::kGreen;
        }
        else
        {
          status = Tr("YOU HOST NO GAME", "ВЫ НЕ ВЕДЁТЕ ИГРУ");
        }
        ImVec2 ss = ui::CapsSize(FontKind::kLabel, status.c_str());
        float sx = cx1 - ss.x;
        ui::Caps(dl, FontKind::kLabel, ImVec2(sx, y), ui::Fade(ui::kText, a), status.c_str());
        ImVec2 dc(sx - 12.0f * s, y + ss.y * 0.5f);
        Dot(dl, dc, dot, hosting || in_game, pulse, a);
      }
      y += ui::FontSize(FontKind::kLabel) + 8.0f * s;
      const char *title = tab == 0 ? Tr("PLAYERS", "ИГРОКИ") : Tr("OPEN ROOMS", "ОТКРЫТЫЕ КОМНАТЫ");
      ImVec2 title_size = ui::CapsSize(FontKind::kTitle, title);
      ui::Caps(dl, FontKind::kTitle, ImVec2(cx0, y), ui::Fade(ui::kText, a), title);
      // The two sections, on a track at the title's right.
      {
        const char *names[2] = {Tr("Players", "Игроки"), Tr("Open rooms", "Открытые комнаты")};
        int counts[2] = {players_count, int(rooms.size())};
        const float chip_h = 36.0f * s, track = 3.0f * s, cgap = 2.0f * s;
        std::string labels[2];
        float widths[2], total = 0.0f;
        for (int i = 0; i < 2; ++i)
        {
          labels[i] = names[i];
          if (counts[i] > 0)
          {
            labels[i] += "  " + std::to_string(counts[i]);
          }
          widths[i] = ui::TextSize(FontKind::kSmall, labels[i].c_str()).x + 40.0f * s;
          total += widths[i] + (i ? cgap : 0.0f);
        }
        float tx = cx1 - track - total, ty = y + (title_size.y - chip_h) * 0.5f + 2.0f * s;
        dl->AddRectFilled(ImVec2(tx - track, ty - track), ImVec2(tx + total + track, ty + chip_h + track),
                          ui::Fade(ui::kInk, 0.55f * a), chip_h * 0.32f + track);
        float mt = tab == 0 ? tx : tx + widths[0] + cgap, mw = widths[tab];
        mark_x = mark_x < 0.0f ? mt : ui::Approach(mark_x, mt, 18.0f);
        mark_w = mark_w < 0.0f ? mw : ui::Approach(mark_w, mw, 18.0f);
        dl->AddRectFilled(ImVec2(mark_x, ty), ImVec2(mark_x + mark_w, ty + chip_h), ui::Fade(ui::kAccent, a), chip_h * 0.32f);
        float px = tx;
        for (int i = 0; i < 2; ++i)
        {
          ImVec2 mn(px, ty), mx(px + widths[i], ty + chip_h);
          ImGui::SetCursorScreenPos(mn);
          ImGui::PushID(i);
          bool clicked = ImGui::InvisibleButton("##section", ImVec2(widths[i], chip_h)) && live;
          bool hovered = live && ImGui::IsItemHovered();
          ImGui::PopID();
          if (clicked)
          {
            SetTab(i, now);
          }
          if (hovered)
          {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
          }
          float h = Eased("section" + std::to_string(i), hovered && i != tab, 20.0f);
          if (h > 0.01f)
          {
            dl->AddRectFilled(mn, mx, ui::Fade(ui::kWhite, 0.08f * h * a), chip_h * 0.32f);
          }
          ImVec2 ls = ui::TextSize(FontKind::kSmall, labels[i].c_str());
          ui::Text(dl, FontKind::kSmall, ImVec2(px + (widths[i] - ls.x) * 0.5f, ty + (chip_h - ls.y) * 0.5f - 1.0f * s),
                   ui::Fade(i == tab ? ui::kOnAccent : ui::Mix(ui::kText, ui::kAccentLight, h), a), labels[i].c_str());
          px += widths[i] + cgap;
        }
      }
      y += title_size.y + 12.0f * s;
      dl->AddLine(ImVec2(cx0, y), ImVec2(cx1, y), ui::Fade(ui::kWhite, 0.13f * a), 1.0f * s);
      dl->AddRectFilled(ImVec2(cx0, y - 1.0f * s), ImVec2(cx0 + 56.0f * s, y + 1.0f * s), ui::Fade(ui::kAccent, a));
      y += 18.0f * s;

      // --- The keys, under the sheet ---
      {
        const float kh = 26.0f * s;
        const float footer_y = y1 + gap + (keys_h - kh) * 0.5f;
        float fx = cx0;
        float label_y = footer_y + (kh - ui::FontSize(FontKind::kLabel)) * 0.5f - 1.0f * s;
        auto legend = [&](const char *text) {
          ui::Caps(dl, FontKind::kLabel, ImVec2(fx + 2.0f * s, label_y), ui::Fade(ui::kMuted, a), text);
          fx += 2.0f * s + ui::CapsSize(FontKind::kLabel, text).x + 26.0f * s;
        };
        fx += ui::KeyCap(dl, ImVec2(fx, footer_y), kh, "1-2", a) + 6.0f * s;
        fx += ui::KeyCap(dl, ImVec2(fx, footer_y), kh, "TAB", a) + 6.0f * s;
        legend(Tr("SECTIONS", "РАЗДЕЛЫ"));
        std::string accept_key = REXCVAR_GET(ao2_invite_accept_key);
        if (!accept_key.empty())
        {
          fx += ui::KeyCap(dl, ImVec2(fx, footer_y), kh, accept_key.c_str(), a) + 6.0f * s;
          legend(Tr("ACCEPT AN INVITE", "ПРИНЯТЬ ПРИГЛАШЕНИЕ"));
        }
        std::string players_key = REXCVAR_GET(ao2_players_key);
        if (!players_key.empty())
        {
          fx += ui::KeyCap(dl, ImVec2(fx, footer_y), kh, players_key.c_str(), a) + 6.0f * s;
          legend(Tr("THIS WINDOW", "ЭТО ОКНО"));
        }
        const char *label = Tr("CLOSE", "ЗАКРЫТЬ");
        float label_w = ui::CapsSize(FontKind::kLabel, label).x;
        float key_w = std::max(kh, ui::CapsSize(FontKind::kLabel, "ESC").x + kh * 0.8f); // as ui::KeyCap
        float total = key_w + 8.0f * s + label_w;
        ImVec2 pos(cx1 - total, footer_y);
        ImGui::SetCursorScreenPos(pos);
        if (ImGui::InvisibleButton("##close", ImVec2(total, kh)) && live)
        {
          BeginClose();
        }
        bool hovered = ImGui::IsItemHovered();
        if (hovered)
        {
          ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        ui::KeyCap(dl, pos, kh, "ESC", a);
        ui::Caps(dl, FontKind::kLabel, ImVec2(pos.x + key_w + 8.0f * s, label_y),
                 ui::Fade(hovered ? ui::kAccentLight : ui::kText, a), label);
      }

      // --- The section's content: slides in from the side it was picked on, scrolls ---
      float t = ui::EaseOutCubic(float(now - tab_changed) / 0.3f);
      float ca = a * ui::Clamp01(float(now - tab_changed) / 0.18f);
      float shift = (1.0f - t) * 24.0f * s * float(tab_dir);
      ImVec2 cmn(cx0 - 8.0f * s, y), cmx(cx1 + 8.0f * s, y1 - 20.0f * s);
      ImGui::SetCursorScreenPos(cmn);
      ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 6.0f * s);
      ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 3.0f * s);
      ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ui::Fade(ui::kWhite, 0.04f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ui::Fade(ui::kAccent, 0.45f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ui::Fade(ui::kAccent, 0.7f));
      ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ui::kAccent);
      if (ImGui::BeginChild(tab == 0 ? "##players_content" : "##rooms_content", ImVec2(cmx.x - cmn.x, cmx.y - cmn.y),
                            ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground))
      {
        ImDrawList *cl = ImGui::GetWindowDrawList();
        ImVec2 o = ImGui::GetCursorScreenPos();
        float gx0 = o.x + 8.0f * s + shift, gx1 = o.x + ImGui::GetContentRegionAvail().x - 14.0f * s + shift;
        float gy = o.y + 4.0f * s;
        const float row_h = 64.0f * s;
        float bottom = tab == 0 ? DrawPlayers(cl, gx0, gx1, gy, row_h, ca, live, now, pulse, hosting, game, in_game,
                                              received, lan, recent, recent_status, online_by_name, found_only, sent,
                                              by_name)
                                : DrawRooms(cl, gx0, gx1, gy, row_h, ca, live, now, pulse, hosting, in_game, rooms_known,
                                            by_name, joins, rooms);
        ImGui::SetCursorScreenPos(ImVec2(o.x, bottom));
        ImGui::Dummy(ImVec2(1.0f, 4.0f * s));
        // What is scrolled past fades into the sheet.
        const float fade = 28.0f * s;
        float wx0 = ImGui::GetWindowPos().x, wx1 = wx0 + ImGui::GetWindowWidth() - 10.0f * s,
              wy0 = ImGui::GetWindowPos().y, wy1 = wy0 + ImGui::GetWindowHeight();
        float above = ui::Clamp01(ImGui::GetScrollY() / fade),
              below = ui::Clamp01((ImGui::GetScrollMaxY() - ImGui::GetScrollY()) / fade);
        ImU32 clear = ui::Fade(ui::kPanel, 0.0f);
        if (above > 0.0f)
        {
          ImU32 top = ui::Fade(ui::kPanel, ca * above);
          cl->AddRectFilledMultiColor(ImVec2(wx0, wy0), ImVec2(wx1, wy0 + fade), top, top, clear, clear);
        }
        if (below > 0.0f)
        {
          ImU32 low = ui::Fade(ui::kPanel, ca * below);
          cl->AddRectFilledMultiColor(ImVec2(wx0, wy1 - fade), ImVec2(wx1, wy1), clear, clear, low, low);
        }
      }
      ImGui::EndChild();
      ImGui::PopStyleColor(4);
      ImGui::PopStyleVar(3);

      ImGui::End();
      ImGui::PopStyleColor();
      return true;
    }

    // A row coming in (when the window opens, or the row is new): its alpha and x offset.
    void RowIn(const std::string &key, double now, int index, float a, float *ra, float *dx)
    {
      double shown = row_shown.try_emplace(key, std::max(now, opened + 0.15 + 0.05 * double(index))).first->second;
      float rt = ui::EaseOutCubic(float(now - shown) / 0.35f);
      *ra = a * rt;
      *dx = (1.0f - rt) * 24.0f * ui::Scale();
    }

    // A row with only a line of text (an empty group says what goes there).
    static void EmptyRow(ImDrawList *dl, float x0, float x1, float y, float row_h, const char *text, float a)
    {
      float s = ui::Scale();
      ImFont *font = ui::Font(FontKind::kSmall);
      float fs = ui::FontSize(FontKind::kSmall);
      float w = x1 - x0 - 40.0f * s;
      float th = font->CalcTextSizeA(fs, FLT_MAX, w, text).y;
      dl->AddText(font, fs, ImVec2(std::floor(x0 + 20.0f * s), std::floor(y + (row_h - th) * 0.5f)), ui::Fade(ui::kMuted, a),
                  text, nullptr, w);
    }

    float DrawPlayers(ImDrawList *dl, float x0, float x1, float y, float row_h, float a, bool live, double now,
                      float pulse, bool hosting, const ao2::ea::HostedGame &game, bool in_game,
                      const std::vector<ReceivedInvite> &received, const std::vector<Peer> &lan,
                      const std::vector<RecentPlayer> &recent, const std::map<std::string, RecentStatus> &recent_status,
                      const std::map<std::string, Peer> &online_by_name, const std::vector<std::string> &found_only,
                      const std::vector<SentInvite> &sent, bool by_name)
    {
      float s = ui::Scale();
      auto &st = state();
      std::string accept_key = REXCVAR_GET(ao2_invite_accept_key);

      // How it goes, for whoever opens this the first time.
      if (in_game)
      {
        y = Steps(dl, x0, x1, y, Tr("YOU ARE IN A CO-OP GAME", "ВЫ В КООПЕРАТИВНОЙ ИГРЕ"),
                  {Tr("Your partner is with you. Invites wait until you are back in the menu.",
                      "Напарник уже с вами. Приглашения подождут, пока вы не вернётесь в меню."),
                   Tr("The players you played with are kept under Recent partners.",
                      "Те, с кем вы играли, сохраняются в «Недавних напарниках».")},
                  a);
      }
      else if (hosting)
      {
        y = Steps(dl, x0, x1, y, Tr("YOUR GAME IS READY: CALL YOUR PARTNER", "ВАША ИГРА СОЗДАНА: ПОЗОВИТЕ НАПАРНИКА"),
                  {Tr("Press INVITE next to your friend below: on your network, a recent partner, or find them by name.",
                      "Нажмите «Пригласить» рядом с другом ниже: в вашей сети, из недавних или найдите его по нику."),
                   (std::string(Tr("Your friend accepts with ", "Друг принимает клавишей ")) + accept_key +
                    Tr(" (or in their own players window) and comes into your lobby.",
                       " (или в своём окне игроков) и попадает в ваше лобби."))
                       .c_str(),
                   Tr("Both press Ready, then you press Start Game.", "Оба нажимаете «Готов», затем вы - «Начать игру».")},
                  a);
      }
      else
      {
        y = Steps(dl, x0, x1, y, Tr("HOW TO PLAY WITH A FRIEND", "КАК ПОИГРАТЬ С ДРУГОМ"),
                  {Tr("Create a game: Campaign → Online Private Co-op → a save slot → character and difficulty.",
                      "Создайте игру: «Кампания» → «Закрытый онлайн-кооператив» → слот сохранения → персонаж и сложность."),
                   Tr("In the lobby press Invite Friend (or open this window): press INVITE next to your friend.",
                      "В лобби нажмите «Пригласить друга» (откроется это окно) и нажмите «Пригласить» рядом с другом."),
                   (std::string(Tr("Invited? A notice comes up: press ", "Вас пригласили? Появится уведомление: нажмите ")) +
                    accept_key + Tr(" or ACCEPT below.", " или «Принять» ниже."))
                       .c_str()},
                  a);
      }

      // --- Invites to this player ---
      if (!received.empty())
      {
        y = Caption(dl, x0, y, Tr("INVITES TO YOU", "ВАС ПРИГЛАШАЮТ"), int(received.size()), a);
        float ih = 76.0f * s;
        for (const ReceivedInvite &inv : received)
        {
          ImVec2 mn(x0, y), mx(x1, y + ih);
          float gr = 16.0f * s;
          dl->AddRectFilled(mn, mx, ui::Fade(ui::kAccent, 0.10f * a), gr);
          dl->AddRect(mn, mx, ui::Fade(ui::kAccent, (0.30f + 0.40f * pulse) * a), gr, ImDrawFlags_None, 1.0f * s);
          Dot(dl, ImVec2(mn.x + 26.0f * s, mn.y + ih * 0.5f), ui::kAccentLight, true, pulse, a);
          ui::Text(dl, FontKind::kHeading, ImVec2(mn.x + 46.0f * s, mn.y + 12.0f * s), ui::Fade(ui::kText, a), inv.name.c_str());
          std::string sub = inv.is_private ? Tr("invites you to a private co-op game", "зовёт в закрытую кооперативную игру")
                                           : Tr("invites you to a co-op game", "зовёт в кооперативную игру");
          ui::Text(dl, FontKind::kSmall, ImVec2(mn.x + 46.0f * s, mn.y + 44.0f * s), ui::Fade(ui::kMuted, a), sub.c_str());
          float frac = ui::Clamp01(1.0f - std::chrono::duration<float>(Clock::now() - inv.received).count() /
                                              std::chrono::duration<float>(kInviteLifetime).count());
          dl->AddRectFilled(ImVec2(mn.x + gr, mx.y - 3.0f * s), ImVec2(mn.x + gr + (mx.x - mn.x - 2.0f * gr) * frac, mx.y - 1.0f * s),
                            ui::Fade(ui::kAccent, 0.8f * a), 1.0f * s);
          float bw = 150.0f * s, bh = 38.0f * s, by = mn.y + (ih - bh) * 0.5f;
          std::string id = std::to_string(inv.id);
          if (ui::Button(("accept" + id).c_str(), ImVec2(mx.x - 18.0f * s - 2.0f * bw - 10.0f * s, by), ImVec2(bw, bh),
                         Tr("ACCEPT", "ПРИНЯТЬ"), ui::ButtonStyle::kPrimary, live, a))
          {
            Answer(inv, true);
            BeginClose();
          }
          if (ui::Button(("decline" + id).c_str(), ImVec2(mx.x - 18.0f * s - bw, by), ImVec2(bw, bh),
                         Tr("DECLINE", "ОТКЛОНИТЬ"), ui::ButtonStyle::kDanger, live, a))
          {
            Answer(inv, false);
          }
          y += ih + 10.0f * s;
        }
        y += 16.0f * s;
      }

      // --- This player's game: its two seats ---
      if (hosting)
      {
        y = Caption(dl, x0, y, game.is_private ? Tr("YOUR GAME  ·  PRIVATE", "ВАША ИГРА  ·  ЗАКРЫТАЯ")
                                               : Tr("YOUR GAME  ·  OPEN", "ВАША ИГРА  ·  ОТКРЫТАЯ"),
                    -1, a);
        std::string partner;
        for (const SentInvite &x : sent)
        {
          if (x.state == SentState::kAccepted)
          {
            partner = x.name;
          }
        }
        float sgap = 14.0f * s, cw = (x1 - x0 - sgap) * 0.5f, ch = 78.0f * s;
        auto seat = [&](float sx, const char *label, std::string name, int mode) { // 0 ready, 1 joining, 2 waiting
          ImVec2 mn(sx, y), mx(sx + cw, y + ch);
          float gr = 16.0f * s;
          dl->AddRectFilled(mn, mx, ui::Fade(ui::kWhite, 0.035f * a), gr);
          dl->AddRect(mn, mx, mode == 2 ? ui::Fade(ui::kAccent, (0.15f + 0.30f * pulse) * a) : ui::Fade(ui::kWhite, 0.07f * a),
                      gr, ImDrawFlags_None, 1.0f * s);
          if (mode == 2)
          {
            name = Tr("WAITING", "ОЖИДАНИЕ") + std::string(size_t(int(now * 2.5) % 4), '.');
          }
          ui::Caps(dl, FontKind::kLabel, ImVec2(mn.x + 20.0f * s, mn.y + 14.0f * s), ui::Fade(ui::kMuted, a), label);
          dl->PushClipRect(mn, ImVec2(mx.x - 44.0f * s, mx.y), true);
          ui::Text(dl, FontKind::kHeading, ImVec2(mn.x + 20.0f * s, mn.y + 36.0f * s),
                   ui::Fade(mode == 2 ? ui::kMuted : ui::kText, a), name.c_str());
          dl->PopClipRect();
          ImVec2 ic(mx.x - 26.0f * s, (mn.y + mx.y) * 0.5f);
          if (mode == 0)
          {
            Dot(dl, ic, ui::kGreen, true, pulse, a);
          }
          else if (mode == 1)
          {
            ui::Spinner(dl, ic, 9.0f * s, 2.5f * s, ui::Fade(ui::kAccent, a));
          }
        };
        seat(x0, Tr("PLAYER 1  ·  HOST", "ИГРОК 1  ·  ХОСТ"), LocalName(), 0);
        if (game.players >= 2)
        {
          seat(x0 + cw + sgap, Tr("PLAYER 2  ·  PARTNER", "ИГРОК 2  ·  НАПАРНИК"),
               partner.empty() ? Tr("PARTNER", "НАПАРНИК") : partner, 0);
        }
        else if (!partner.empty())
        {
          seat(x0 + cw + sgap, Tr("PLAYER 2  ·  JOINING", "ИГРОК 2  ·  ПОДКЛЮЧАЕТСЯ"), partner, 1);
        }
        else
        {
          seat(x0 + cw + sgap, Tr("PLAYER 2", "ИГРОК 2"), "", 2);
        }
        y += ch + 26.0f * s;
      }

      int index = 0;
      // A player's row: dot, name, the line under it, the invite button.
      auto player_row = [&](const std::string &key, const Address &to, const std::string &name, ImU32 dot, bool ring,
                            const std::string &sub, bool can_invite) {
        float ra, dx;
        RowIn(key, now, index++, a, &ra, &dx);
        ImVec2 mn(x0 + dx, y), mx(x1 + dx, y + row_h);
        RowHover(dl, key, mn, mx, live, ra);
        if (auto f = row_flash.find(key); f != row_flash.end())
        {
          float ft = 1.0f - float(now - f->second) / 0.7f;
          if (ft > 0.0f)
          {
            dl->AddRectFilled(ImVec2(mn.x + 4.0f * s, mn.y + 4.0f * s), ImVec2(mx.x - 4.0f * s, mx.y - 4.0f * s),
                              ui::Fade(ui::kAccent, 0.25f * ft * ra), 12.0f * s);
          }
        }
        Dot(dl, ImVec2(mn.x + 26.0f * s, mn.y + row_h * 0.5f), dot, ring, pulse, ra);
        ui::Text(dl, FontKind::kBody, ImVec2(mn.x + 46.0f * s, mn.y + 11.0f * s), ui::Fade(ui::kText, ra), name.c_str());
        ui::Text(dl, FontKind::kSmall, ImVec2(mn.x + 46.0f * s, mn.y + 36.0f * s), ui::Fade(ui::kMuted, ra), sub.c_str());
        if (can_invite)
        {
          InviteControls(to, name, key, mn, mx, hosting, game.players, sent, live, ra, now);
        }
        y += row_h;
      };
      auto state_sub = [&](const Peer &p, const char *where) {
        std::string sub = std::string(where) + "  ·  " + StateText(p.state);
        if (p.hosting)
        {
          sub += p.room == "public" ? Tr("  ·  hosts an open game", "  ·  ведёт открытую игру")
                                    : Tr("  ·  hosts a game", "  ·  ведёт игру");
        }
        return sub;
      };
      auto peer_dot = [](const Peer &p) {
        return p.state == "game" ? ui::kGreen : p.state == "lobby" ? ui::kAccentLight : ui::kMuted;
      };

      // --- The LAN / VPN ---
      y = Caption(dl, x0, y, Tr("ON YOUR NETWORK  ·  LAN AND VPN", "В ВАШЕЙ СЕТИ  ·  ЛОКАЛЬНАЯ СЕТЬ И VPN"), int(lan.size()), a);
      Group(dl, x0, x1, y, std::max<int>(1, int(lan.size())), row_h, a);
      if (lan.empty())
      {
        EmptyRow(dl, x0, x1, y, row_h,
                 Tr("Nobody here yet. Players on the same network or Radmin VPN show up by themselves.",
                    "Пока никого. Игроки в одной сети с вами или в Radmin VPN появятся здесь сами."),
                 a);
        y += row_h;
      }
      // A recent partner on the LAN stays there (once), marked.
      auto is_recent = [&](const std::string &name) {
        return std::any_of(recent.begin(), recent.end(), [&](const RecentPlayer &r) { return Lower(r.name) == Lower(name); });
      };
      for (const Peer &p : lan)
      {
        std::string sub = state_sub(p, IpString(p.address.ip).c_str());
        if (is_recent(p.name))
        {
          sub += Tr("  ·  recent partner", "  ·  недавний напарник");
        }
        player_row("lan" + p.name + "@" + IpString(p.address.ip), p.address, p.name, peer_dot(p), p.hosting, sub, true);
      }
      y += 26.0f * s;

      // --- Recent partners (those not on the LAN now) ---
      std::vector<RecentPlayer> away;
      for (const RecentPlayer &rp : recent)
      {
        if (std::none_of(lan.begin(), lan.end(), [&](const Peer &p) { return Lower(p.name) == Lower(rp.name); }))
        {
          away.push_back(rp);
        }
      }
      y = Caption(dl, x0, y, Tr("RECENT PARTNERS", "НЕДАВНИЕ НАПАРНИКИ"), int(away.size()), a);
      Group(dl, x0, x1, y, std::max<int>(1, int(away.size())), row_h, a);
      if (away.empty())
      {
        EmptyRow(dl, x0, x1, y, row_h,
                 recent.empty() ? Tr("The players you play co-op with show up here, to invite them again in one click.",
                                     "Здесь появятся те, с кем вы сыграете в кооп, чтобы позвать их снова в один клик.")
                                : Tr("Your recent partners are on your network now (above).",
                                     "Ваши недавние напарники сейчас в вашей сети (выше)."),
                 a);
        y += row_h;
      }
      for (const RecentPlayer &rp : away)
      {
        std::string key = "recent" + Lower(rp.name);
        auto op = online_by_name.find(Lower(rp.name));
        auto rs = recent_status.find(Lower(rp.name));
        if (op != online_by_name.end())
        {
          const Peer &p = op->second;
          player_row(key, p.address, p.name, peer_dot(p), p.hosting,
                     state_sub(p, Tr("online", "в сети")) + "  ·  " + AgoText(rp.when), true);
        }
        else if (rs != recent_status.end() && rs->second.online)
        {
          player_row(key, Address{rs->second.vip, Port()}, rp.name, ui::kMuted, false,
                     std::string(Tr("online", "в сети")) + "  ·  " + AgoText(rp.when), true);
        }
        else
        {
          bool asked = rs != recent_status.end();
          player_row(key, {}, rp.name, ui::Fade(ui::kMuted, 0.5f), false,
                     std::string(!by_name ? Tr("not on your network", "не в вашей сети")
                                 : asked  ? Tr("offline", "не в сети")
                                          : Tr("checking…", "проверяю…")) +
                         "  ·  " + AgoText(rp.when),
                     false);
        }
      }
      y += 26.0f * s;

      // --- By name (or address) ---
      {
        // A name search that finished: the player is reached and listed under Found.
        std::lock_guard lock(search->mutex);
        if (search->done)
        {
          search->done = false;
          if (search->result == "online")
          {
            ao2::opnet::Connect(search->vip);
            Address addr{search->vip, Port()};
            std::lock_guard slock(st.mutex);
            if (std::find(st.manual.begin(), st.manual.end(), addr) == st.manual.end())
            {
              st.manual.push_back(addr);
            }
            if (std::none_of(st.found.begin(), st.found.end(), [&](const std::string &n) { return Lower(n) == Lower(search->name); }))
            {
              st.found.push_back(search->name);
            }
            st.recent_status[Lower(search->name)] = {true, search->vip};
            st.next_beacon = Clock::now();
            error.clear();
            note = search->name + Tr(" is online: invite them below.", " в сети: пригласите его ниже.");
          }
          else
          {
            note.clear();
            error = search->result == "offline"   ? search->name + Tr(" is offline now.", " сейчас не в сети.")
                    : search->result == "unknown" ? std::string(Tr("No player is called ", "Игрока с ником ")) + search->name +
                                                        Tr(".", " нет.")
                                                  : std::string(Tr("The server did not answer, try again.",
                                                                   "Сервер не ответил, попробуйте ещё раз."));
          }
        }
      }
      y = Caption(dl, x0, y, by_name ? Tr("FIND BY NAME", "НАЙТИ ПО НИКУ") : Tr("FIND BY ADDRESS", "НАЙТИ ПО АДРЕСУ"),
                  int(found_only.size()), a);
      int rows = int(found_only.size()) + 1;
      Group(dl, x0, x1, y, rows, row_h, a);
      for (const std::string &n : found_only)
      {
        auto op = online_by_name.find(Lower(n));
        if (op != online_by_name.end())
        {
          player_row("found" + Lower(n), op->second.address, op->second.name, peer_dot(op->second), op->second.hosting,
                     state_sub(op->second, Tr("found by name", "найден по нику")), true);
        }
        else
        {
          auto it = recent_status.find(Lower(n));
          uint32_t vip = it != recent_status.end() ? it->second.vip : 0;
          player_row("found" + Lower(n), Address{vip, Port()}, n, ui::kMuted, false,
                     Tr("found by name  ·  connecting…", "найден по нику  ·  соединяюсь…"), vip != 0);
        }
      }
      // The field and its button, in the group's last row.
      {
        ImGui::PushFont(ui::Font(FontKind::kBody), ui::FontSize(FontKind::kBody));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, a);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f * s, 9.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * s);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::Fade(ui::kInk, 0.55f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::Fade(ui::kInk, 0.70f));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui::Fade(ui::kInk, 0.80f));
        ImGui::PushStyleColor(ImGuiCol_Border, ui::Fade(ui::kWhite, 0.10f));
        ImGui::PushStyleColor(ImGuiCol_Text, ui::kText);
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, ui::kMuted);
        ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ui::Fade(ui::kAccent, 0.45f));
        float bw = 180.0f * s;
        float field_w = std::min(420.0f * s, x1 - x0 - bw - 54.0f * s);
        float fh = ui::FontSize(FontKind::kBody) + 18.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(x0 + 18.0f * s, y + (row_h - fh) * 0.5f));
        ImGui::SetNextItemWidth(field_w);
        bool enter = ImGui::InputTextWithHint("##address", by_name ? Tr("Friend's name or IP", "Ник друга или IP")
                                                                   : Tr("IP or IP:port", "IP или IP:порт"),
                                              address, sizeof(address), ImGuiInputTextFlags_EnterReturnsTrue);
        float field_h = ImGui::GetItemRectSize().y;
        ImGui::PopStyleColor(7);
        ImGui::PopStyleVar(4);
        ImGui::PopFont();
        float by = y + (row_h - field_h) * 0.5f;
        if ((ui::Button("find", ImVec2(x0 + 18.0f * s + field_w + 12.0f * s, by), ImVec2(bw, field_h),
                        Tr("FIND", "НАЙТИ"), ui::ButtonStyle::kOutline, live, a) ||
             enter) &&
            live)
        {
          Find(by_name);
        }
        bool searching_name = false;
        {
          std::lock_guard lock(search->mutex);
          searching_name = search->busy;
        }
        float mid = y + row_h * 0.5f;
        if (searching_name)
        {
          ui::Spinner(dl, ImVec2(x1 - 30.0f * s, mid), 8.0f * s, 2.5f * s, ui::Fade(ui::kAccent, a));
          RightCaps(dl, Tr("SEARCHING", "ИЩУ"), ui::kText, x1 - 48.0f * s, mid, a);
        }
        y += row_h;
      }
      y += 8.0f * s;
      if (!error.empty())
      {
        y = Small(dl, x0 + 4.0f * s, x1, y, ui::kRed, error.c_str(), a) + 6.0f * s;
      }
      else if (!note.empty())
      {
        y = Small(dl, x0 + 4.0f * s, x1, y, ui::kAccentLight, note.c_str(), a) + 6.0f * s;
      }
      std::string you = std::string(Tr("Your name is ", "Ваш ник: ")) + LocalName() +
                        (by_name ? Tr(" - a friend finds you by it. Strangers do not see you in their lists.",
                                      " - по нему вас найдёт друг. Посторонние в своих списках вас не видят.")
                                 : Tr(".", "."));
      y = Small(dl, x0 + 4.0f * s, x1, y, ui::kMuted, you.c_str(), a) + 10.0f * s;
      return y;
    }

    // FIND: a name on the OpenPortroid server, else an address.
    void Find(bool by_name)
    {
      auto &st = state();
      Address addr;
      std::string text = address;
      while (!text.empty() && text.back() == ' ')
      {
        text.pop_back();
      }
      while (!text.empty() && text.front() == ' ')
      {
        text.erase(text.begin());
      }
      note.clear();
      // On the OpenPortroid server a word without a dot is a name (not a host name to look up).
      bool name_like = by_name && text.find('.') == std::string::npos && text.find(':') == std::string::npos;
      if (!name_like && ParseAddress(text, &addr))
      {
        std::lock_guard lock(st.mutex);
        if (std::find(st.manual.begin(), st.manual.end(), addr) == st.manual.end())
        {
          st.manual.push_back(addr);
        }
        st.next_beacon = Clock::now();
        error.clear();
        note = Tr("Asked that address: the player shows up under Your network once their game answers.",
                  "Запрос отправлен: игрок появится в «Вашей сети», когда его игра ответит.");
      }
      else if (name_like && !text.empty() && text.size() <= 15 &&
               std::all_of(text.begin(), text.end(), [](char c) {
                 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
               }))
      {
        std::shared_ptr<NameSearch> ns = search;
        std::lock_guard lock(ns->mutex);
        if (!ns->busy)
        {
          ns->busy = true;
          ns->name = text;
          error.clear();
          std::thread([ns, text]() {
            uint32_t vip = 0;
            std::string result = ao2::ea::TunnelFindPlayer(text, &vip);
            std::lock_guard lock(ns->mutex);
            ns->busy = false;
            ns->done = true;
            ns->result = result;
            ns->vip = vip;
          }).detach();
        }
      }
      else
      {
        error = by_name ? Tr("A name is Latin letters, digits, _ and -, up to 15; or an IP address.",
                             "Ник: латиница, цифры, _ и -, до 15 знаков; или IP-адрес.")
                        : Tr("That is not an address.", "Это не адрес.");
      }
    }

    template <typename RoomT>
    float DrawRooms(ImDrawList *dl, float x0, float x1, float y, float row_h, float a, bool live, double now, float pulse,
                    bool hosting, bool in_game, bool rooms_known, bool by_name, const std::map<Address, PendingJoin> &joins,
                    const std::vector<RoomT> &rooms)
    {
      float s = ui::Scale();
      y = Steps(dl, x0, x1, y, Tr("HOW TO JOIN SOMEONE'S GAME", "КАК ЗАЙТИ В ЧУЖУЮ ИГРУ"),
                {Tr("A room is an open co-op game someone created. Pick one and press JOIN.",
                    "Комната - это открытая кооперативная игра другого игрока. Выберите её и нажмите «Войти»."),
                 Tr("The host's game sends you an invite and yours takes it by itself; it asks for a save slot "
                    "and goes to the host's lobby.",
                    "Игра хозяина пришлёт приглашение, ваша примет его сама: спросит слот сохранения и перейдёт в лобби хозяина."),
                 Tr("Your own room: Campaign → Online Public Co-op → a save slot → Continue. It shows up here for others; "
                    "a friend you invite by name on the Players page.",
                    "Своя комната: «Кампания» → «Открытый онлайн-кооператив» → слот → «Продолжить». Она появится здесь у других, "
                    "а друга позовите по нику на странице «Игроки».")},
                a);

      y = Caption(dl, x0, y, Tr("OPEN ROOMS", "ОТКРЫТЫЕ КОМНАТЫ"), int(rooms.size()), a);
      if (rooms.empty())
      {
        // Radar: rings, a turning sweep with a fading trail (the list fills by itself).
        float rh = 132.0f * s;
        Group(dl, x0, x1, y, 1, rh, a);
        ImVec2 rc(x0 + 76.0f * s, y + rh * 0.5f);
        float rr = 46.0f * s;
        for (float k : {1.0f, 0.66f, 0.33f})
        {
          dl->AddCircle(rc, rr * k, ui::Fade(ui::kWhite, 0.09f * a), 40, 1.0f * s);
        }
        float ang = float(now) * 2.2f;
        for (int i = 0; i < 8; ++i)
        {
          dl->PathLineTo(rc);
          dl->PathArcTo(rc, rr, ang - 0.1f * float(i + 1), ang - 0.1f * float(i), 4);
          dl->PathFillConvex(ui::Fade(ui::kAccent, 0.30f * (1.0f - float(i) / 8.0f) * a));
        }
        dl->AddLine(rc, ImVec2(rc.x + std::cos(ang) * rr, rc.y + std::sin(ang) * rr), ui::Fade(ui::kAccent, a), 2.0f * s);
        dl->AddCircleFilled(rc, 3.0f * s, ui::Fade(ui::kAccent, a));
        float tx = x0 + 150.0f * s;
        const char *head = !by_name || rooms_known ? Tr("No open rooms yet", "Открытых комнат пока нет")
                                                   : Tr("Asking the server…", "Спрашиваю сервер…");
        ui::Text(dl, FontKind::kHeading, ImVec2(tx, y + 30.0f * s), ui::Fade(ui::kText, a), head);
        Small(dl, tx, x1 - 20.0f * s, y + 66.0f * s, ui::kMuted,
              Tr("The list refreshes by itself every few seconds. Create your own room and wait here, or invite a friend by name.",
                 "Список обновляется сам каждые несколько секунд. Создайте свою комнату и ждите, или позовите друга по нику."),
              a);
        return y + rh + 20.0f * s;
      }
      Group(dl, x0, x1, y, int(rooms.size()), row_h, a);
      int index = 0;
      for (const auto &room : rooms)
      {
        std::string key = "room" + Lower(room.host);
        float ra, dx;
        RowIn(key, now, index++, a, &ra, &dx);
        ImVec2 mn(x0 + dx, y), mx(x1 + dx, y + row_h);
        RowHover(dl, key, mn, mx, live, ra);
        Dot(dl, ImVec2(mn.x + 26.0f * s, mn.y + row_h * 0.5f), ui::kAccentLight, true, pulse, ra);
        ui::Text(dl, FontKind::kBody, ImVec2(mn.x + 46.0f * s, mn.y + 11.0f * s), ui::Fade(ui::kText, ra), room.host.c_str());
        char seats[16];
        std::snprintf(seats, sizeof(seats), "%d/%d", room.players, room.max_players);
        std::string sub = ChapterText(room.chapter) + "  ·  " + Tr("players ", "игроков ") + seats + "  ·  " +
                          (room.lan ? Tr("on your network", "в вашей сети") : Tr("over the internet", "через интернет"));
        ui::Text(dl, FontKind::kSmall, ImVec2(mn.x + 46.0f * s, mn.y + 36.0f * s), ui::Fade(ui::kMuted, ra), sub.c_str());
        float bw = 180.0f * s, bh = 36.0f * s, mid = mn.y + row_h * 0.5f;
        ImVec2 bp(mx.x - 14.0f * s - bw, mid - bh * 0.5f);
        // This room's request: waiting for the host, or its answer.
        const PendingJoin *pj = nullptr;
        for (const auto &[addr, j] : joins)
        {
          if (Lower(j.host) == Lower(room.host))
          {
            pj = &j;
          }
        }
        if (pj && pj->error.empty() && Clock::now() - pj->since < kJoinWait)
        {
          ui::Spinner(dl, ImVec2(mx.x - 30.0f * s, mid), 8.0f * s, 2.5f * s, ui::Fade(ui::kAccent, ra));
          RightCaps(dl, Tr("ASKING THE HOST", "ЖДЁМ ХОЗЯИНА"), ui::kText, mx.x - 48.0f * s, mid, ra);
        }
        else
        {
          if (pj)
          {
            RightCaps(dl, pj->error.empty() ? Tr("NO ANSWER", "НЕТ ОТВЕТА") : pj->error.c_str(), ui::kRed, bp.x - 14.0f * s,
                      mid, ra);
          }
          bool can = live && !hosting && !in_game;
          if (ui::Button(("join" + key).c_str(), bp, ImVec2(bw, bh), Tr("JOIN", "ВОЙТИ"), ui::ButtonStyle::kPrimary, can, ra))
          {
            JoinRoom(room.host, room.lan, room.address, room.vip);
          }
        }
        y += row_h;
      }
      y += 10.0f * s;
      if (hosting)
      {
        y = Small(dl, x0 + 4.0f * s, x1, y, ui::kMuted,
                  Tr("You host a game of your own: leave its lobby to join another room.",
                     "Вы ведёте свою игру: выйдите из её лобби, чтобы зайти в чужую комнату."),
                  a) +
            8.0f * s;
      }
      else if (in_game)
      {
        y = Small(dl, x0 + 4.0f * s, x1, y, ui::kMuted,
                  Tr("You are in a co-op game: rooms can be joined from the menu.",
                     "Вы в кооперативной игре: в комнату можно зайти из меню."),
                  a) +
            8.0f * s;
      }
      return y + 10.0f * s;
    }
  };

  // The last players window opened (TogglePlayers).
  std::mutex g_players_window_mutex;
  std::weak_ptr<PlayersWindow> g_players_window;

  // -------------------------------------------------------------------------
  // Guest memory
  // -------------------------------------------------------------------------

  void Store32(uint8_t *base, uint32_t addr, uint32_t v)
  {
    v = std::byteswap(v);
    std::memcpy(base + addr, &v, 4);
  }

  void Store64(uint8_t *base, uint32_t addr, uint64_t v)
  {
    v = std::byteswap(v);
    std::memcpy(base + addr, &v, 8);
  }

  uint64_t Load64(const uint8_t *base, uint32_t addr)
  {
    uint64_t v;
    std::memcpy(&v, base + addr, 8);
    return std::byteswap(v);
  }
} // namespace

namespace ao2::invite
{
  void Start()
  {
    if (!REXCVAR_GET(ao2_invites) || g_started.exchange(true))
    {
      return;
    }
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
    {
      Log("cannot create the socket (error %d)", WSAGetLastError());
      return;
    }
    BOOL on = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&on), sizeof(on));
    // A partner's mask arrives in bursts of kMaskBurst packets.
    int rcvbuf = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&rcvbuf), sizeof(rcvbuf));
    // Port unreachable answers to earlier sends must not end recvfrom.
    DWORD no = 0, ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &no, sizeof(no), nullptr, 0, &ret, nullptr, nullptr);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    std::string bind_ip = rex::cvar::GetFlagByName("net_bind_ip");
    addr.sin_addr.s_addr = INADDR_ANY;
    if (!bind_ip.empty())
    {
      inet_pton(AF_INET, bind_ip.c_str(), &addr.sin_addr);
    }
    addr.sin_port = htons(Port());
    if (bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
    {
      // Another game on this PC has the port: any port, found through our
      // own announcements (answers come back to it).
      Log("UDP %u taken (error %d), using another port", unsigned(Port()), WSAGetLastError());
      addr.sin_port = 0;
      if (bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      {
        Log("cannot bind (error %d)", WSAGetLastError());
        closesocket(s);
        return;
      }
    }
    int len = sizeof(addr);
    getsockname(s, reinterpret_cast<sockaddr *>(&addr), &len);
    state().socket = s;
    Log("presence on UDP %s:%u as '%s'", IpString(addr.sin_addr.s_addr).c_str(), ntohs(addr.sin_port),
        LocalName().c_str());
    std::thread(Loop).detach();
  }

  void ShowPlayers()
  {
    if (!g_started)
    {
      return;
    }
    {
      std::lock_guard lock(state().mutex);
      state().window_open = true;
      state().next_beacon = Clock::now();
      if (!state().poller)
      {
        state().poller = true;
        std::thread(Poll).detach();
      }
    }
    auto window = std::make_shared<PlayersWindow>();
    {
      std::lock_guard lock(g_players_window_mutex);
      g_players_window = window;
    }
    ao2::menu::OpenWindow("players", [window]() { return window->Draw(); }, /*own_escape=*/true);
  }

  void TogglePlayers()
  {
    std::shared_ptr<PlayersWindow> window;
    {
      std::lock_guard lock(g_players_window_mutex);
      window = g_players_window.lock();
    }
    bool open;
    {
      std::lock_guard lock(state().mutex);
      open = state().window_open;
    }
    // A window already closing (Esc, Close, the key) opens again. The key
    // comes on the UI thread, where the window draws (closing).
    if (open && window && window->closing < 0.0 && !window->close_requested.exchange(true))
    {
      return;
    }
    ShowPlayers();
  }

  void ShowRooms()
  {
    g_players_tab = 1;
    std::shared_ptr<PlayersWindow> window;
    {
      std::lock_guard lock(g_players_window_mutex);
      window = g_players_window.lock();
    }
    bool open;
    {
      std::lock_guard lock(state().mutex);
      open = state().window_open;
    }
    if (!open || !window || window->closing >= 0.0)
    {
      ShowPlayers();
    }
  }

  void JoinFirstRoom()
  {
    auto &st = state();
    std::string host;
    bool lan = false;
    Address at;
    uint32_t vip = 0;
    {
      std::lock_guard lock(st.mutex);
      for (const auto &g : st.rooms)
      {
        if (host.empty() && Lower(g.host) != Lower(LocalName()))
        {
          host = g.host;
          vip = g.vip;
        }
      }
      for (const auto &[a, p] : st.peers)
      {
        if (host.empty() && !IsVirtualAddress(a.ip) && p.hosting && p.room == "public" && p.players < 2)
        {
          host = p.name;
          lan = true;
          at = a;
        }
      }
    }
    Log("scripted join: %s", host.empty() ? "no open room" : host.c_str());
    if (!host.empty())
    {
      JoinRoom(host, lan, at, vip);
    }
  }

  void InviteAll()
  {
    std::vector<Peer> peers;
    {
      std::lock_guard lock(state().mutex);
      for (const auto &[a, p] : state().peers)
      {
        peers.push_back(p);
      }
    }
    Log("inviting all: %zu player(s) found", peers.size());
    for (const Peer &p : peers)
    {
      std::string error;
      if (!Invite(p.address, p.name, &error))
      {
        Log("cannot invite %s: this game hosts nothing", p.name.c_str());
      }
    }
  }

  void InviteAddress(uint32_t ip, const std::string &steam_name)
  {
    // The name that player's game goes by (its HELLO), not the Steam one.
    std::string name = steam_name;
    {
      std::lock_guard lock(state().mutex);
      for (const auto &[address, peer] : state().peers)
      {
        if (address.ip == ip && !peer.name.empty())
        {
          name = peer.name;
          break;
        }
      }
    }
    std::string error;
    if (g_started && !Invite({ip, Port()}, name, &error))
    {
      Log("not invited %s: %s", name.c_str(), error.c_str());
    }
  }

  void SendSkip(uint32_t frame)
  {
    if (!g_started)
    {
      return;
    }
    std::string packet = Build("SKIP", {{"frame", std::to_string(frame)}, {"iid", InstanceId()}});
    std::vector<Address> targets;
    {
      std::lock_guard lock(state().mutex);
      for (const auto &[a, p] : state().peers)
      {
        targets.push_back(a);
      }
    }
    for (const Address &a : targets)
    {
      SendTo(a, packet);
    }
  }

  void SendTeleport(uint32_t frame, const std::string &to, const std::string &move)
  {
    if (!g_started)
    {
      return;
    }
    std::string packet =
        Build("TELEPORT", {{"frame", std::to_string(frame)}, {"to", to}, {"move", move}, {"iid", InstanceId()}});
    std::vector<Address> targets;
    {
      std::lock_guard lock(state().mutex);
      for (const auto &[a, p] : state().peers)
      {
        targets.push_back(a);
      }
    }
    for (const Address &a : targets)
    {
      SendTo(a, packet);
    }
  }

  void SendResync(const std::string &type, uint32_t frame, const std::string &a, const std::string &b)
  {
    if (!g_started)
    {
      return;
    }
    std::string packet = Build(type, {{"frame", std::to_string(frame)}, {"a", a}, {"b", b}, {"iid", InstanceId()}});
    std::vector<Address> targets;
    {
      std::lock_guard lock(state().mutex);
      for (const auto &[to, p] : state().peers)
      {
        if (p.state == "game")
        {
          targets.push_back(to);
        }
      }
    }
    for (const Address &to : targets)
    {
      SendTo(to, packet);
    }
  }

  void SetSimSettings(const SimSettings &own, const SimSettings &effective)
  {
    std::lock_guard lock(state().mutex);
    g_sim_own = own;
    g_sim_effective = effective;
  }

  bool HostingGame()
  {
    ao2::ea::HostedGame game;
    return MyHostedGame(&game);
  }

  bool HostSimSettings(SimSettings *out)
  {
    constexpr auto kFresh = std::chrono::seconds(4);
    Address server;
    bool have_server = ServerAddress(&server);
    auto now = Clock::now();
    std::lock_guard lock(state().mutex);
    const Peer *found = nullptr;
    for (const auto &[a, p] : state().peers)
    {
      if (!p.hosting || !p.sim_known || now - p.seen > kFresh)
      {
        continue;
      }
      if (!found || (have_server && a.ip == server.ip))
      {
        found = &p;
      }
    }
    if (found)
    {
      *out = found->sim_own;
    }
    return found != nullptr;
  }

  bool PartnerHasInEffect(const SimSettings &s)
  {
    constexpr auto kFresh = std::chrono::seconds(4);
    auto now = Clock::now();
    std::lock_guard lock(state().mutex);
    for (const auto &[a, p] : state().peers)
    {
      if (!p.hosting && p.sim_known && p.state == "game" && now - p.seen <= kFresh && p.sim_effective == s)
      {
        return true;
      }
    }
    return false;
  }

  bool HasPendingInvite()
  {
    std::lock_guard lock(state().mutex);
    return !state().received.empty();
  }

  void AcceptPendingInvite()
  {
    ReceivedInvite inv;
    {
      std::lock_guard lock(state().mutex);
      if (state().received.empty())
      {
        return;
      }
      inv = state().received.back();
    }
    Answer(inv, true);
  }

  bool FetchMaskList(const std::string &player, std::vector<MaskInfo> *out)
  {
    Address to;
    if (!g_started || !PeerByName(player, &to))
    {
      Log("masks of %s: not among the players found", player.c_str());
      return false;
    }
    auto &w = mask_wait();
    std::unique_lock lock(w.mutex);
    uint32_t q = w.next_q++;
    std::string packet = Build("MLISTQ", {{"q", std::to_string(q)}});
    for (int tries = 0; tries < 3 && !w.lists.count(q); ++tries)
    {
      lock.unlock();
      SendTo(to, packet);
      lock.lock();
      w.cv.wait_for(lock, std::chrono::seconds(1), [&] { return w.lists.count(q) != 0; });
    }
    auto it = w.lists.find(q);
    if (it == w.lists.end())
    {
      Log("masks of %s: no answer", player.c_str());
      return false;
    }
    *out = std::move(it->second);
    w.lists.erase(it);
    Log("masks of %s: %zu listed", player.c_str(), out->size() / 2);
    return true;
  }

  bool FetchMaskFile(const std::string &player, const std::string &name, bool thumb, size_t size,
                     std::vector<char> *out)
  {
    Address to;
    if (!g_started || size == 0 || !PeerByName(player, &to))
    {
      return false;
    }
    auto &w = mask_wait();
    std::unique_lock lock(w.mutex);
    uint32_t q = w.next_q++;
    MaskFetch &fe = w.fetches[q];
    fe.name = name;
    fe.kind = thumb ? 'T' : 'F';
    fe.size = size;
    size_t total = (size + kMaskChunk - 1) / kMaskChunk;
    fe.chunks.resize(total);
    fe.have.assign(total, false);
    auto start = Clock::now(), deadline = start + std::chrono::seconds(20);
    int asks = 0;
    while (fe.got < total && !fe.gone && Clock::now() < deadline)
    {
      size_t first = size_t(std::find(fe.have.begin(), fe.have.end(), false) - fe.have.begin());
      uint32_t cnt = uint32_t((std::min)(size_t(kMaskBurst), total - first));
      std::string packet = Build("MGETQ", {{"q", std::to_string(q)},
                                           {"name", name},
                                           {"k", std::string(1, fe.kind)},
                                           {"off", std::to_string(first)},
                                           {"cnt", std::to_string(cnt)}});
      ++asks;
      lock.unlock();
      SendTo(to, packet);
      lock.lock();
      // Until this burst is all here (or seems lost).
      w.cv.wait_for(lock, std::chrono::milliseconds(600), [&] {
        return fe.gone || std::all_of(fe.have.begin() + first, fe.have.begin() + first + cnt, [](bool b) { return b; });
      });
    }
    bool ok = fe.got == total;
    if (ok)
    {
      out->clear();
      out->reserve(size);
      for (const auto &c : fe.chunks)
      {
        out->insert(out->end(), c.begin(), c.end());
      }
    }
    Log("mask %s %s of %s: %s, %zu bytes, %d asks, %lld ms", name.c_str(), thumb ? "THUMB" : "FULL",
        player.c_str(), ok ? "received" : (fe.gone ? "gone" : "timed out"), ok ? out->size() : size_t(0), asks,
        static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()));
    w.fetches.erase(q);
    return ok;
  }
} // namespace ao2::invite

// ---------------------------------------------------------------------------
// Guest hooks
// ---------------------------------------------------------------------------

// XamShowGameInviteUI(user, recipients, count, text) - the guide's "invite
// friends" list (UE3 ShowInviteUI, from the lobby's Invite button).
extern "C" REX_FUNC(__imp__sub_82E964E8);
extern "C" REX_FUNC(sub_82E964E8)
{
  if (!g_started)
  {
    __imp__sub_82E964E8(ctx, base);
    return;
  }
  Log("game asks for the invite UI (user %u)", ctx.r3.u32);
  ao2::invite::ShowPlayers();
  ctx.r3.u64 = 0; // ERROR_SUCCESS
}

// XamShowFriendsUI(user) - the guide's friends list.
extern "C" REX_FUNC(__imp__sub_82E96498);
extern "C" REX_FUNC(sub_82E96498)
{
  if (!g_started)
  {
    __imp__sub_82E96498(ctx, base);
    return;
  }
  Log("game asks for the friends UI (user %u)", ctx.r3.u32);
  ao2::invite::ShowPlayers();
  ctx.r3.u64 = 0;
}

// XInviteGetAcceptedInfo(user, XINVITE_INFO *info): the last accepted invite.
// XINVITE_INFO: +0 xuidInvitee, +8 xuidInviter, +16 dwTitleID, +20
// XSESSION_INFO (+20 XNKID, +28 XNADDR, +64 XNKEY), +80 fFromGameInvite.
extern "C" REX_FUNC(__imp__sub_82FCCDF0);
extern "C" REX_FUNC(sub_82FCCDF0)
{
  ReceivedInvite inv;
  {
    std::lock_guard lock(state().mutex);
    if (!state().have_accepted)
    {
      __imp__sub_82FCCDF0(ctx, base);
      return;
    }
    inv = state().accepted;
  }
  uint32_t user = ctx.r3.u32;
  uint32_t info = ctx.r4.u32;
  // The invitee is the signed-in player: XUSER_SIGNIN_INFO into the buffer.
  ctx.r3.u64 = user;
  ctx.r4.u64 = 5;
  ctx.r5.u64 = info;
  sub_82E93A58(ctx, base);
  uint64_t invitee = ctx.r3.u32 == 0 ? Load64(base, info) : 0;
  std::memset(base + info, 0, 84);
  Store64(base, info + 0, invitee);
  Store64(base, info + 8, inv.inviter_xuid);
  auto *ks = rex::system::kernel_state();
  Store32(base, info + 16, ks ? ks->title_id() : 0);
  Store64(base, info + 20, inv.session_id);
  std::memcpy(base + info + 28, inv.xnaddr.data(), 36);
  Store32(base, info + 80, 1);
  Log("XInviteGetAcceptedInfo(user %u): invitee %016llx, inviter %s %016llx, session %016llx", user,
      (unsigned long long)invitee, inv.name.c_str(), (unsigned long long)inv.inviter_xuid,
      (unsigned long long)inv.session_id);
  ctx.r3.u64 = 0;
}
