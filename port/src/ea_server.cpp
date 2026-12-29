// ea_server.cpp - Built-in EA online server for Army of Two: The 40th Day co-op.
//
// The game finds its partner through EA's servers (gone):
//   FESL      (TCP 18131) login: NuXBL360Login -> lkey / userId,
//   Theater   (TCP 18485) lobby: create / list / enter games,
//   Messenger (TCP 13505) presence.
// The server is the first game's (its FESL is on 18480 and logs in with
// XBL360Login) with what this game adds: the Nucleus login, the association
// lists, telemetry / locker / entitlement queries, and the game of a host
// looked up by XUID with its players (GDAT, GDET, PDAT) after an invite.
// The co-op game itself then runs peer to peer between the two consoles (VDP
// UDP port 1000, see the SDK's xam_net.cpp), so all a server has to do is
// matchmaking. This implements just what the game uses, for two players: the
// host runs it in its own game (--ao2_coop_server=true), the partner points
// the game at the host (--ao2_coop_host=<host ip>).
//
// Packets: 4-byte type, u32 BE status/flags, u32 BE total length, then
// "key=value\n" lines ended by NUL. Requests from the game carry 0x40000000
// (Theater) / 0xC0000000 | id (FESL) in the flags.
//
// Joining (found by tracing the game): everybody, the host included, enters
// a game the same way - EGAM, the server forwards EGRQ to the host, the host
// answers EGRS (ALLOWED / REASON) and the player receives EGEG with the
// host's address. The host's game manager only starts hosting after its own
// EGEG; it recognizes its own request by the UID field (= FESL userId) and
// registers the partner in its Xbox Live session with the XUID field.
// Refusals are EGEG with status 'jden' (the client crashes on other forms).
// The client drops a connection that stays silent for 240 s, so the server
// pings every 30 s.
//
// Public games: a player who starts from an empty save slot (or "New") asks
// for the open games of that chapter first (GLST with FILTER-ATTR-U-*) and
// enters one, or creates its own; "Continue" creates one straight away.
// Invites (coop_invite.cpp): the invited game asks for the inviter's game by
// XUID (GDAT XUID=, TYPE=G) and waits for GDAT, GDET and one PDAT per player
// (the GDAT's AP) before it enters with EGAM.
//
// Addresses: each player sends its XNADDR (R-XNADDR, base64) with the
// address of its own adapter. The server replaces it with the address it
// actually sees that player at (and the host's with the address the partner
// reached the server at), so LAN and VPN setups work without configuration.
#include "ea_server.h"
#include "log_files.h"
#include "mask_locker.h"
#include "openportroid.h"
#include "openportroid_net.h"
#include "steam_net.h"

// clang-format off
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
// The standalone server also builds on Linux (the public lobby server).
#include <arpa/inet.h>
#include <cerrno>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
constexpr SOCKET INVALID_SOCKET = -1;
inline int closesocket(SOCKET s) { return close(s); }
inline int WSAGetLastError() { return errno; }
#endif
// clang-format on

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>

REXCVAR_DEFINE_STRING(ao2_net_mode, "openportroid", "Online",
                      "Online play: openportroid (the OpenPortroid server, ao2_openportroid_server: anyone on the "
                      "internet, no VPN or open ports), lan (LAN / VPN: ao2_coop_server, ao2_coop_host) or steam "
                      "(as lan, and Steam friends and lobbies through Steam's relays while Steam runs: steam_net.cpp).");
REXCVAR_DEFINE_STRING(ao2_openportroid_server, "openportroid.com", "Online",
                      "The OpenPortroid server (ao2_net_mode = openportroid): the lobby over HTTP (port 80), the "
                      "game traffic over UDP ao2_openportroid_port.");
REXCVAR_DEFINE_UINT32(ao2_openportroid_port, 18500, "Online",
                      "The OpenPortroid server's UDP port: NAT punching between the players and the relay.");
REXCVAR_DEFINE_STRING(ao2_openportroid_key, "", "Online",
                      "This player's key on the OpenPortroid server (32 hex digits, kept by the launcher): the "
                      "player name claimed with it is this player's. Empty: a new key each run, no own name.");
REXCVAR_DEFINE_BOOL(ao2_coop_server, false, "Online",
                    "LAN co-op host (ao2_net_mode = lan): run the EA lobby server (TCP 18131, 18485, 13505) in "
                    "this game. The partner connects with ao2_coop_host = this computer's IP (VPN/LAN/public).");
REXCVAR_DEFINE_STRING(ao2_coop_host, "", "Online",
                      "LAN co-op partner (ao2_net_mode = lan): IP address of the player who runs ao2_coop_server.");

namespace ao2::ea
{
  namespace
  {
    constexpr uint16_t kFeslPort = 18131;
    constexpr uint16_t kTheaterPort = 18485;
    constexpr uint16_t kMessengerPort = 13505;
    uint16_t advertised_messenger_port = kMessengerPort;
    constexpr uint16_t kDiscoveryPort = 18490;
    constexpr auto kKeepAlive = std::chrono::seconds(30);

    using Fields = std::vector<std::pair<std::string, std::string>>;

#ifdef _WIN32
    constexpr int kSendFlags = 0;
    void LocalTime(const std::time_t *t, std::tm *out) { localtime_s(out, t); }
    void UtcTime(const std::time_t *t, std::tm *out) { gmtime_s(out, t); }
#else
    constexpr int kSendFlags = MSG_NOSIGNAL; // a closed peer must not kill the server
    void LocalTime(const std::time_t *t, std::tm *out) { localtime_r(t, out); }
    void UtcTime(const std::time_t *t, std::tm *out) { gmtime_r(t, out); }
#endif

    // ---------------------------------------------------------------------
    // Log (ea_server.log in the working directory)
    // ---------------------------------------------------------------------

    std::mutex g_log_mutex;
    bool g_log_console = false;

    void Log(const char *fmt, ...)
    {
      std::lock_guard lock(g_log_mutex);
      static FILE *f = ao2::OpenLogFile("ea_server.log");
      std::time_t now = std::time(nullptr);
      std::tm local = {};
      LocalTime(&now, &local);
      char line[2048];
      int n = std::snprintf(line, sizeof(line), "[%02d:%02d:%02d] ", local.tm_hour, local.tm_min, local.tm_sec);
      va_list args;
      va_start(args, fmt);
      std::vsnprintf(line + n, sizeof(line) - n, fmt, args);
      va_end(args);
      if (f)
      {
        std::fprintf(f, "%s\n", line);
        std::fflush(f);
      }
      if (g_log_console)
      {
        std::printf("%s\n", line);
        std::fflush(stdout);
      }
    }

    std::string Describe(const Fields &fields)
    {
      std::string s;
      for (const auto &[k, v] : fields)
      {
        if (!s.empty())
        {
          s += ' ';
        }
        s += k + '=' + (v.size() > 48 ? v.substr(0, 48) + "..." : v);
      }
      return s;
    }

    // ---------------------------------------------------------------------
    // Fields and packets
    // ---------------------------------------------------------------------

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

    // Theater quotes names containing spaces. Keep the original wire value
    // for replies, but compare the actual name with the local gamertag.
    std::string_view PlayerName(std::string_view value)
    {
      if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        return value.substr(1, value.size() - 2);
      return value;
    }

    bool PrivateGame(const Fields &fields)
    {
      std::string v = Get(fields, "B-U-Private");
      return v == "1" || v == "true" || v == "TRUE" || v == "True";
    }

    void Set(Fields &fields, std::string_view key, std::string value)
    {
      for (auto &[k, v] : fields)
      {
        if (k == key)
        {
          v = std::move(value);
          return;
        }
      }
      fields.emplace_back(std::string(key), std::move(value));
    }

    uint64_t ToU64(const std::string &s, uint64_t fallback = 0)
    {
      if (s.empty())
      {
        return fallback;
      }
      char *end = nullptr;
      unsigned long long v = std::strtoull(s.c_str(), &end, 10);
      return end && *end == '\0' ? v : fallback;
    }

    uint32_t Tag(const char (&s)[5])
    {
      return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 |
             uint8_t(s[3]);
    }

    struct Packet
    {
      std::string type;
      uint32_t flags = 0;
      Fields fields;
    };

    std::string Build(const std::string &type, uint32_t flags, const Fields &fields)
    {
      std::string body;
      for (const auto &[k, v] : fields)
      {
        body += k;
        body += '=';
        body += v;
        body += '\n';
      }
      body += '\0';
      uint32_t length = uint32_t(12 + body.size());
      std::string out = type.substr(0, 4);
      out.resize(4, ' ');
      for (uint32_t v : {flags, length})
      {
        out += char(v >> 24);
        out += char(v >> 16);
        out += char(v >> 8);
        out += char(v);
      }
      return out + body;
    }

    Fields ParseBody(const char *p, size_t n)
    {
      Fields fields;
      std::string line;
      for (size_t i = 0; i <= n; i++)
      {
        char c = i < n ? p[i] : '\n';
        if (c == '\0' || c == '\n')
        {
          size_t eq = line.find('=');
          if (eq != std::string::npos)
          {
            fields.emplace_back(line.substr(0, eq), line.substr(eq + 1));
          }
          line.clear();
          if (c == '\0')
          {
            break;
          }
          continue;
        }
        line += c;
      }
      return fields;
    }

    // ---------------------------------------------------------------------
    // Addresses (XNADDR in base64, IPv4 in network order)
    // ---------------------------------------------------------------------

    constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    std::string Base64Encode(const std::vector<uint8_t> &in)
    {
      std::string out;
      for (size_t i = 0; i < in.size(); i += 3)
      {
        uint32_t v = uint32_t(in[i]) << 16;
        if (i + 1 < in.size())
          v |= uint32_t(in[i + 1]) << 8;
        if (i + 2 < in.size())
          v |= in[i + 2];
        out += kBase64[(v >> 18) & 63];
        out += kBase64[(v >> 12) & 63];
        out += i + 1 < in.size() ? kBase64[(v >> 6) & 63] : '=';
        out += i + 2 < in.size() ? kBase64[v & 63] : '=';
      }
      return out;
    }

    std::vector<uint8_t> Base64Decode(const std::string &in)
    {
      std::vector<uint8_t> out;
      uint32_t v = 0;
      int bits = 0;
      for (char c : in)
      {
        const char *pos = std::strchr(kBase64, c);
        if (c == '=' || !pos || !c)
        {
          continue;
        }
        v = (v << 6) | uint32_t(pos - kBase64);
        bits += 6;
        if (bits >= 8)
        {
          bits -= 8;
          out.push_back(uint8_t(v >> bits));
        }
      }
      return out;
    }

    uint32_t ParseIp(const std::string &text)
    {
      in_addr a = {};
      return inet_pton(AF_INET, text.c_str(), &a) == 1 ? a.s_addr : 0;
    }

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
      return (ntohl(ip) >> 24) == 127 && !opnet::IsVirtual(ip) && !steam::IsVirtual(ip);
    }

    // Loopback, LAN and carrier-grade NAT / Tailscale addresses.
    bool IsPrivate(uint32_t ip)
    {
      uint32_t h = ntohl(ip);
      return IsLoopback(ip) || h >> 24 == 10 || h >> 20 == 0xAC1 || h >> 16 == 0xC0A8 || h >> 22 == (100 << 2 | 1);
    }

    // The server's address on the internet (SetPublicAddress), 0 when not set.
    std::atomic<uint32_t> g_public_ip{0};

    // XNADDR: ina, inaOnline, wPortOnline, abEnet[6], abOnline[20] (the
    // SDK puts the IP into abOnline[0..3] too).
    std::string RewriteXnAddr(const std::string &xnaddr, uint32_t ip)
    {
      std::vector<uint8_t> raw = Base64Decode(xnaddr);
      if (raw.size() != 36 || !ip)
      {
        return xnaddr;
      }
      for (int offset : {0, 4, 16})
      {
        std::memcpy(raw.data() + offset, &ip, 4);
      }
      return Base64Encode(raw);
    }

    // ---------------------------------------------------------------------
    // Connections
    // ---------------------------------------------------------------------

    class Conn : public std::enable_shared_from_this<Conn>
    {
    public:
      Conn(SOCKET s, const char *kind) : socket_(s), kind_(kind)
      {
        sockaddr_in a = {};
        socklen_t len = sizeof(a);
        if (getpeername(s, reinterpret_cast<sockaddr *>(&a), &len) == 0)
        {
          peer_ip_ = a.sin_addr.s_addr;
          peer_port_ = ntohs(a.sin_port);
        }
        len = sizeof(a);
        if (getsockname(s, reinterpret_cast<sockaddr *>(&a), &len) == 0)
        {
          local_ip_ = a.sin_addr.s_addr;
        }
      }
      virtual ~Conn() { closesocket(socket_); }

      void Run()
      {
        Log("%s connection from %s:%u", kind_, IpString(peer_ip_).c_str(), peer_port_);
        std::string buffer;
        auto next_ping = std::chrono::steady_clock::now() + kKeepAlive;
        char chunk[16384];
        while (true)
        {
          fd_set fds;
          FD_ZERO(&fds);
          FD_SET(socket_, &fds);
          timeval tv = {1, 0};
          int ready = select(int(socket_) + 1, &fds, nullptr, nullptr, &tv);
          if (ready < 0)
          {
            break;
          }
          if (std::chrono::steady_clock::now() >= next_ping)
          {
            KeepAlive();
            next_ping = std::chrono::steady_clock::now() + kKeepAlive;
          }
          if (ready == 0)
          {
            OnIdle();
            continue;
          }
          int n = recv(socket_, chunk, sizeof(chunk), 0);
          if (n <= 0)
          {
            break;
          }
          buffer.append(chunk, size_t(n));
          while (buffer.size() >= 12)
          {
            auto u32 = [&](size_t o) {
              return uint32_t(uint8_t(buffer[o])) << 24 | uint32_t(uint8_t(buffer[o + 1])) << 16 |
                     uint32_t(uint8_t(buffer[o + 2])) << 8 | uint8_t(buffer[o + 3]);
            };
            uint32_t length = u32(8);
            if (length < 12 || length > (1u << 20))
            {
              std::string hex;
              for (size_t i = 0; i < buffer.size() && i < 64; i++)
              {
                char b[4];
                std::snprintf(b, sizeof(b), "%02X ", uint8_t(buffer[i]));
                hex += b;
              }
              Log("%s: bad packet length %u, closing (%zu bytes: %s)", kind_, length, buffer.size(), hex.c_str());
              buffer.clear();
              goto done;
            }
            if (buffer.size() < length)
            {
              break;
            }
            Packet p;
            p.type = buffer.substr(0, 4);
            p.flags = u32(4);
            p.fields = ParseBody(buffer.data() + 12, length - 12);
            buffer.erase(0, length);
            if (p.type != "PING" && p.type != "linv" && !(p.type == "fsys" && Get(p.fields, "TXN") == "Ping"))
            {
              Log("%s[%s] <- %s %08X %s", kind_, name_.c_str(), p.type.c_str(), p.flags,
                  Describe(p.fields).c_str());
            }
            OnPacket(p);
          }
        }
      done:
        closed_ = true;
        OnClose();
        Log("%s[%s] closed", kind_, name_.c_str());
      }

      bool Send(const std::string &type, uint32_t flags, const Fields &fields, bool quiet = false)
      {
        if (!quiet)
        {
          Log("%s[%s] -> %s%s %s", kind_, name_.c_str(), type.c_str(),
              flags & 0x00FFFFFF && !(flags & 0x80000000) ? " (error)" : "", Describe(fields).c_str());
        }
        std::string data = Build(type, flags, fields);
        std::lock_guard lock(send_mutex_);
        size_t sent = 0;
        while (sent < data.size())
        {
          int n = send(socket_, data.data() + sent, int(data.size() - sent), kSendFlags);
          if (n <= 0)
          {
            return false;
          }
          sent += size_t(n);
        }
        return true;
      }

      uint32_t peer_ip() const { return peer_ip_; }
      uint32_t local_ip() const { return local_ip_; }
      // The server's address this player reaches it at: the public one for a
      // player on the internet when the server is behind NAT (it only sees
      // its LAN address), else the one the connection arrived at.
      uint32_t server_ip() const
      {
        uint32_t pub = g_public_ip;
        return pub && !tunneled_ && !IsPrivate(peer_ip_) ? pub : local_ip_;
      }
      // A player through the tunnel (StartTunnelBridge): the connection comes
      // from nginx; the player is at `ip`, and its game reaches the server at
      // its own tunnel, `local` (127.0.0.1, or its net_bind_ip).
      void SetTunnel(uint32_t ip, uint32_t local, const std::string &key)
      {
        peer_ip_ = ip;
        local_ip_ = local;
        tunneled_ = true;
        key_ = key;
      }
      bool closed() const { return closed_; }
      const std::string &name() const { return name_; }

    protected:
      virtual void OnPacket(const Packet &p) = 0;
      virtual void KeepAlive() {}
      virtual void OnIdle() {}
      virtual void OnClose() {}

      SOCKET socket_;
      const char *kind_;
      uint32_t peer_ip_ = 0;
      uint32_t local_ip_ = 0;
      uint16_t peer_port_ = 0;
      bool tunneled_ = false;
      std::string key_; // the player's key (X-AO2-Key), through the tunnel
      std::string name_ = "?";
      std::atomic<bool> closed_{false};
      std::mutex send_mutex_;
    };

    class TheaterConn;

    struct Player
    {
      uint32_t pid = 0;
      uint64_t uid = 0;
      std::string name;
      std::weak_ptr<TheaterConn> connection;
    };

    struct Game
    {
      uint32_t gid = 0;
      struct Offer {
        uint64_t id;
        std::weak_ptr<TheaterConn> guest;
        std::chrono::steady_clock::time_point expires;
      };
      std::map<uint64_t, Offer> offers;
      std::map<uint64_t, std::weak_ptr<TheaterConn>> invited;
      std::shared_ptr<TheaterConn> host;
      Fields fields; // CGAM, updated by UGAM
      std::map<uint32_t, std::weak_ptr<TheaterConn>> pending;
      // CGAM reserves the host slot even before its own EGRS.
      int Joined() const
      {
        int count = 1;
        for (const auto &player : players)
          if (player.connection.lock() != host) ++count;
        return count;
      }
      std::string xnaddr;          // host's R-XNADDR
      std::vector<Player> players; // entered (EGEG sent), the host first
    };

    struct State
    {
      std::mutex mutex;
      std::map<uint32_t, Game> games;
      std::map<uint64_t, std::weak_ptr<TheaterConn>> theater_clients;
      uint64_t next_offer = 1;
      uint32_t next_gid = 1;
      uint32_t next_pid = 1;
      uint64_t inviter_xuid = 0;
      std::string inviter_name;
      std::map<uint64_t, std::string> names;                  // userId -> gamertag
      std::map<uint64_t, std::string> xuids;                  // userId -> XUID (decimal)
      std::map<uint64_t, std::weak_ptr<Conn>> progress_clients;
      bool data_loaded = false;
      bool data_dirty = false;
      bool retry_pending = false;
      // What the game keeps on EA's servers (ea_server_data.txt, see LoadData).
      std::map<uint64_t, std::map<std::string, std::string>> stats; // owner -> stat key -> value
      struct Entitlement
      {
        std::string group, tag, product, project, granted;
      };
      // Full XUIDs. A request is directed, an accepted pair is stored once.
      std::map<uint64_t, std::string> nicknames;
      std::map<std::pair<uint64_t, uint64_t>, bool> links;
      std::map<uint64_t, std::vector<Entitlement>> entitlements; // userId -> granted
    };

    // ---------------------------------------------------------------------
    // The players' stats and entitlements, kept across runs
    // ---------------------------------------------------------------------
    //
    // The game sends its career totals after a checkpoint (rank UpdateStats:
    // u.N.o = owner, u.N.s.M.k / v, ut = 0: the value is the new total, 64 of
    // them as sp_* keys) and grants an entitlement per achievement (acct
    // NuGrantEntitlement, groupName Ao2TFD360_achievements). EA's servers kept
    // both; here they go to ea_server_data.txt in the working directory, one
    // tab-separated line each:
    //   N <XUID> <gamertag>
    //   P <sender XUID> <recipient XUID> (pending), F for accepted
    //   S <owner> <key> <value>
    //   E <userId> <group> <tag> <product> <project> <grant date>
    constexpr const char *kDataFile = "ea_server_data.txt";

    void LoadData(State &st)
    {
      if (st.data_loaded)
        return;
      std::ifstream in(kDataFile);
      if (!in)
      {
        std::error_code ec;
        st.data_loaded = !std::filesystem::exists(kDataFile, ec) && !ec;
        if (!st.data_loaded)
          Log("ea data: cannot read %s, deferring replacement", kDataFile);
        return;
      }
      decltype(st.nicknames) nicknames;
      decltype(st.links) links;
      decltype(st.stats) stats;
      decltype(st.entitlements) grants;
      std::string line;
      while (std::getline(in, line))
      {
        std::vector<std::string> parts;
        size_t start = 0;
        for (size_t tab; (tab = line.find('\t', start)) != std::string::npos; start = tab + 1)
        {
          parts.push_back(line.substr(start, tab - start));
        }
        parts.push_back(line.substr(start));
        if (parts.size() == 3 && parts[0] == "N")
          nicknames[ToU64(parts[1])] = parts[2];
        else if (parts.size() == 3 && (parts[0] == "F" || parts[0] == "P"))
          links[{ToU64(parts[1]), ToU64(parts[2])}] = parts[0] == "F";
        else if (parts.size() == 4 && parts[0] == "S")
        {
          stats[ToU64(parts[1])][parts[2]] = parts[3];
        }
        else if (parts.size() == 7 && parts[0] == "E")
        {
          grants[ToU64(parts[1])].push_back({parts[2], parts[3], parts[4], parts[5], parts[6]});
        }
      }
      if (!in.eof() || in.bad())
      {
        Log("ea data: incomplete read of %s, deferring replacement", kDataFile);
        return;
      }
      for (auto &[id, name] : st.nicknames) nicknames[id] = std::move(name);
      st.nicknames = std::move(nicknames);
      st.links = std::move(links);
      // A locked startup snapshot can become readable after clients sent
      // absolute totals. Keep the new values and the original grant dates.
      for (auto &[uid, updates] : st.stats)
        for (auto &[key, value] : updates)
          stats[uid][key] = std::move(value);
      for (auto &[uid, updates] : st.entitlements)
      {
        auto &list = grants[uid];
        for (auto &e : updates)
          if (std::none_of(list.begin(), list.end(), [&](const auto &old) {
                return old.group == e.group && old.tag == e.tag;
              }))
            list.push_back(std::move(e));
      }
      st.stats = std::move(stats);
      st.entitlements = std::move(grants);
      st.data_loaded = true;
    }

    // Under st.mutex. Written to a temporary file first: a crash mid-write keeps the old data.
    void SaveData(State &st)
    {
      // Retry an unsuccessful write even on a repeated absolute update.
      if (!st.data_dirty)
        return;
      LoadData(st);
      if (!st.data_loaded)
        return;
      std::string tmp = std::string(kDataFile) + ".tmp";
      {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
        {
          Log("ea data: cannot write %s", tmp.c_str());
          return;
        }
        for (const auto &[id, name] : st.nicknames)
          out << "N\t" << id << '\t' << name << '\n';
        for (const auto &[pair, accepted] : st.links)
          out << (accepted ? "F\t" : "P\t") << pair.first << '\t' << pair.second << '\n';
        for (const auto &[owner, stats] : st.stats)
          for (const auto &[k, v] : stats)
            out << "S\t" << owner << '\t' << k << '\t' << v << '\n';
        for (const auto &[uid, list] : st.entitlements)
          for (const auto &e : list)
            out << "E\t" << uid << '\t' << e.group << '\t' << e.tag << '\t' << e.product << '\t' << e.project
                << '\t' << e.granted << '\n';
        out.close();
        if (!out)
        {
          Log("ea data: failed to finish %s", tmp.c_str());
          return;
        }
      }
      // Never unlink the last good snapshot before replacing it.
#ifdef _WIN32
      if (!MoveFileExA(tmp.c_str(), kDataFile, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
      {
        Log("ea data: cannot replace %s (error %lu)", kDataFile, GetLastError());
        return;
      }
#else
      if (std::rename(tmp.c_str(), kDataFile) != 0)
      {
        Log("ea data: cannot replace %s (errno %d)", kDataFile, errno);
        return;
      }
#endif
      st.data_dirty = false;
    }

    // A field value from the game without the file's separators.
    std::string Clean(std::string v)
    {
      for (char &c : v)
        if (c == '\t' || c == '\n' || c == '\r')
          c = ' ';
      return v;
    }

    // The grant date of an entitlement.
    std::string UtcNow()
    {
      std::time_t t = std::time(nullptr);
      std::tm utc = {};
      UtcTime(&t, &utc);
      char buf[32];
      std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%MZ", &utc);
      return buf;
    }

    const std::shared_ptr<State> &ServerState()
    {
      static const auto instance = [] {
        auto st = std::make_shared<State>();
        LoadData(*st);
        return st;
      }();
      return instance;
    }

    State &state() { return *ServerState(); }

    // Under the same mutex as the update. If the file is temporarily locked,
    // persist the latest snapshot even if both players have disconnected.
    void SaveOrRetry()
    {
      auto &st = state();
      SaveData(st);
      if (!st.data_dirty || st.retry_pending)
        return;
      st.retry_pending = true;
      std::thread([pending = ServerState()] {
        for (int delay = 1;; delay = std::min(delay * 2, 60))
        {
          std::this_thread::sleep_for(std::chrono::seconds(delay));
          std::lock_guard lock(pending->mutex);
          SaveData(*pending);
          if (!pending->data_dirty)
          {
            pending->retry_pending = false;
            return;
          }
        }
      }).detach();
    }

    // ---------------------------------------------------------------------
    // FESL: login
    // ---------------------------------------------------------------------

    // A guest may receive a final report for counters already observed locally.
    // Keep the pre-match value so a report replaces only this match's contribution.
    struct GuestValue
    {
      double base = 0, current = 0;
      bool native = false, reported = false;
    };
    struct GuestSession
    {
      uint64_t owner = 0;
      uint32_t controller = 0, pri = 0;
      std::map<std::string, GuestValue> counters;
    };
    GuestSession guest_session; // under state().mutex
    std::atomic<uint64_t> local_owner{0};

    std::string StatNumber(double value)
    {
      char buf[64];
      std::snprintf(buf, sizeof(buf), "%.4f", value);
      return buf;
    }

    // Shared by the local lobby and the client side of the OpenPortroid tunnel.
    Fields Progress(const Packet &p, uint64_t uid)
    {
      std::string txn = Get(p.fields, "TXN");
      Fields out = {{"TXN", txn}};
      if (p.type == "rank" && txn == "UpdateStats")
      {
        // u.[] owners, each u.N.o with u.N.s.[] stats (k, v; ut 0 = the new value).
        size_t changed = 0;
        {
          std::lock_guard lock(state().mutex);
          LoadData(state());
          uint64_t owners = ToU64(Get(p.fields, "u.[]"));
          for (uint64_t u = 0; u < owners && u < 16; ++u)
          {
            std::string pre = "u." + std::to_string(u) + ".";
            uint64_t owner = ToU64(Get(p.fields, pre + "o"), uid);
            auto &stats = state().stats[owner];
            uint64_t count = ToU64(Get(p.fields, pre + "s.[]"));
            for (uint64_t i = 0; i < count && i < 1024; ++i)
            {
              std::string sp = pre + "s." + std::to_string(i) + ".";
              std::string k = Clean(Get(p.fields, sp + "k")), v = Clean(Get(p.fields, sp + "v"));
              if (k.empty() || (v.empty() && Get(p.fields, sp + "ut", "0") != "0"))
              {
                continue;
              }
              std::string ut = Get(p.fields, sp + "ut", "0");
              if (owner == guest_session.owner && guest_session.pri && ut != "3")
                guest_session.counters[k].reported = true;
              if (ut == "1" || ut == "2")
              {
                auto it = stats.find(k);
                if (it != stats.end())
                {
                  double previous = std::strtod(it->second.c_str(), nullptr);
                  double next = std::strtod(v.c_str(), nullptr);
                  if (ut == "1" ? next <= previous : next >= previous) continue;
                }
              }
              else if (ut == "3")
              {
                // MP sends match deltas, including negative points.
                double previous = std::strtod(stats[k].c_str(), nullptr);
                if (owner == guest_session.owner && guest_session.pri)
                {
                  auto &counter = guest_session.counters[k];
                  if (!counter.reported && (counter.native || counter.current != 0)) previous = counter.base;
                  counter.reported = true;
                }
                v = StatNumber(previous + std::strtod(v.c_str(), nullptr));
              }
              if (stats[k] != v)
              {
                stats[k] = v;
                ++changed;
              }
            }
          }
          if (changed)
            state().data_dirty = true;
          SaveOrRetry();
        }
        return out;
      }
      if (p.type == "recp" && Get(p.fields, "recordName") == "CurrentRanking" &&
          (txn == "AddRecordAsMap" || txn == "UpdateRecordAsMap" || txn == "GetRecordAsMap"))
      {
        std::lock_guard lock(state().mutex);
        LoadData(state());
        auto &stats = state().stats[ToU64(Get(p.fields, "owner"), uid)];
        const char *key = "values.{CurrentRanking}";
        if (txn == "GetRecordAsMap")
          out.emplace_back(key, stats.count("CurrentRanking") ? stats.at("CurrentRanking") : "0");
        else
        {
          // Login issues two Add requests with zero, even for an existing player.
          auto value = Clean(Get(p.fields, key));
          if (!value.empty() && (txn == "UpdateRecordAsMap" || !stats.count("CurrentRanking")))
          {
            stats["CurrentRanking"] = value;
            state().data_dirty = true;
            SaveOrRetry();
          }
        }
        return out;
      }
      bool ranked = txn == "GetRankedStatsForOwners";
      if (p.type != "rank" || (!ranked && txn != "GetStats")) return {};
      std::lock_guard lock(state().mutex);
      LoadData(state());
      auto keys = std::min<uint64_t>(ToU64(Get(p.fields, "keys.[]")), 1024);
      auto owners = ranked ? std::min<uint64_t>(ToU64(Get(p.fields, "owners.[]")), 16) : 1;
      if (ranked) out.emplace_back("rankedStats.[]", std::to_string(owners));
      for (uint64_t u = 0; u < owners; ++u)
      {
        auto index = std::to_string(u);
        auto owner = ToU64(Get(p.fields, ranked ? "owners." + index + ".ownerId" : "owner"), uid);
        std::string prefix = "stats.";
        if (ranked)
        {
          prefix = "rankedStats." + index + ".";
          out.emplace_back(prefix + "ownerId", std::to_string(owner));
          out.emplace_back(prefix + "ownerType", "1");
          prefix += "rankedStats.";
        }
        out.emplace_back(prefix + "[]", std::to_string(keys));
        const auto &stats = state().stats[owner];
        for (uint64_t i = 0; i < keys; ++i)
        {
          auto k = Get(p.fields, "keys." + std::to_string(i));
          auto it = stats.find(k);
          auto path = prefix + std::to_string(i);
          out.emplace_back(path + ".key", k);
          out.emplace_back(path + ".value", it == stats.end() ? "0.0" : it->second);
          if (ranked) out.emplace_back(path + ".rank", "0");
        }
      }
      return out;
    }

    void ReceiveGuestStats(const Fields &fields, uint64_t uid)
    {
      if (!uid || Get(fields, "TXN") != "UpdateStats" || Get(fields, "u.[]") != "1" ||
          ToU64(Get(fields, "u.0.o")) != uid) return;
      auto count = ToU64(Get(fields, "u.0.s.[]"));
      if (!count || count > 1024) return;
      for (uint64_t i = 0; i < count; ++i)
        if (!Get(fields, "u.0.s." + std::to_string(i) + ".k").starts_with("mp_")) return;
      Progress({"rank", 0, fields}, uid);
    }

    // Gamertags are UTF-8. Match Latin and Russian letters independently of
    // the server's locale, preserving the original spelling in the result.
    std::string FoldNick(std::string name)
    {
      for (size_t i = 0; i < name.size(); ++i)
      {
        unsigned char c = name[i];
        if (c >= 'A' && c <= 'Z') name[i] += 32;
        if (c != 0xd0 || i + 1 == name.size()) continue;
        unsigned char d = name[i + 1];
        if (d >= 0x90 && d <= 0x9f) name[i + 1] = char(d + 32);
        else if ((d >= 0xa0 && d <= 0xaf) || d == 0x81)
        {
          name[i] = char(0xd1);
          name[i + 1] = char(d == 0x81 ? 0x91 : d - 32);
        }
      }
      return name;
    }

    std::string InviteToMatch(uint64_t self, uint64_t target);
    std::string MatchInvitation(uint64_t self);

    Fields FriendsReply(uint64_t self, const Fields &request)
    {
      auto &st = state();
      std::lock_guard lock(st.mutex);
      LoadData(st);
      if (!self || !st.data_loaded || !st.nicknames.contains(self)) return {{"status", "unavailable"}};
      auto action = Get(request, "TXN");
      auto target = ToU64(Get(request, "target"));
      auto query = FoldNick(Get(request, "query").substr(0, 64));
      std::string status = "ok";
      if (action == "Invite")
        status = InviteToMatch(self, target);
      else if (action != "List")
      {
        auto outgoing = st.links.find({self, target});
        auto incoming = st.links.find({target, self});
        auto full = [&](uint64_t id) {
          return std::count_if(st.links.begin(), st.links.end(), [id](const auto &entry) {
            return entry.first.first == id || entry.first.second == id;
          }) >= 100;
        };
        if (!target || target == self || !st.nicknames.contains(target)) status = "invalid";
        else if (action == "Request" && outgoing == st.links.end() && incoming == st.links.end())
        {
          if (full(self) || full(target)) status = "full";
          else st.links[{self, target}] = false;
        }
        else if (action == "Accept" && incoming != st.links.end() && !incoming->second)
          incoming->second = true;
        else if (action == "Decline" && incoming != st.links.end() && !incoming->second)
          st.links.erase(incoming);
        else if (action == "Cancel" && outgoing != st.links.end() && !outgoing->second)
          st.links.erase(outgoing);
        else status = "changed";
        if (status == "ok")
        {
          st.data_dirty = true;
          SaveOrRetry();
          if (st.data_dirty) status = "saving";
        }
      }

      Fields result = {{"status", status}, {"self", std::to_string(self)}, {"name", st.nicknames.at(self)}};
      if (auto host = MatchInvitation(self); !host.empty()) result.emplace_back("inviter", host);
      unsigned count = 0;
      auto add = [&](uint64_t id, const char *kind) {
        auto it = st.nicknames.find(id);
        if (it == st.nicknames.end()) return;
        auto prefix = std::to_string(count++) + ".";
        result.emplace_back(prefix + "id", std::to_string(id));
        result.emplace_back(prefix + "name", it->second);
        result.emplace_back(prefix + "kind", kind);
      };
      for (auto &[pair, accepted] : st.links)
      {
        if (pair.first == self) add(pair.second, accepted ? "friend" : "sent");
        if (pair.second == self) add(pair.first, accepted ? "friend" : "incoming");
      }
      if (!query.empty())
      {
        unsigned matches = 0;
        for (auto &[id, name] : st.nicknames)
        {
          if (id == self || FoldNick(name) != query || st.links.contains({self, id}) ||
              st.links.contains({id, self})) continue;
          add(id, "match");
          if (++matches == 32) break;
        }
      }
      result.emplace_back("count", std::to_string(count));
      return result;
    }

    Fields LanReply(uint64_t self, const Fields &request);

    class FeslConn : public Conn
    {
    public:
      explicit FeslConn(SOCKET s) : Conn(s, "FESL") {}

    protected:
      void KeepAlive() override { Send("fsys", 0x80000000, {{"TXN", "Ping"}}, true); }

      void OnPacket(const Packet &p) override
      {
        uint32_t reply = 0x80000000 | (p.flags & 0x00FFFFFF);
        std::string txn = Get(p.fields, "TXN");
        if (p.type == "fsys" && txn == "Hello")
        {
          std::string ip = IpString(server_ip());
          char now[64];
          std::time_t t = std::time(nullptr);
          std::tm utc = {};
          UtcTime(&t, &utc);
          std::strftime(now, sizeof(now), "\"%b-%d-%Y %H:%M:%S UTC\"", &utc);
          Send("fsys", reply,
               {{"TXN", "Hello"},
                {"domainPartition.domain", "eagames"},
                {"domainPartition.subDomain", "AO2"},
                {"messengerIp", ip},
                {"messengerPort", std::to_string(advertised_messenger_port)},
                {"activityTimeoutSecs", "0"},
                {"curTime", now},
                {"theaterIp", ip},
                {"theaterPort", std::to_string(kTheaterPort)}});
          Send("fsys", 0x80000000, {{"TXN", "MemCheck"}, {"memcheck.[]", "0"}, {"type", "0"}, {"salt", "5"}});
        }
        else if (p.type == "fsys" && (txn == "MemCheck" || txn == "Goodbye"))
        {
          // Answers / notifications, nothing to send.
        }
        else if (p.type == "fsys" && txn == "Ping")
        {
          if (p.flags & 0x40000000) // the client's own ping, not an answer to ours
          {
            Send("fsys", reply, {{"TXN", "Ping"}}, true);
          }
        }
        else if (p.type == "fsys" && txn == "GetPingSites")
        {
          Send("fsys", reply,
               {{"TXN", "GetPingSites"},
                {"minPingSitesToPing", "0"},
                {"pingSites.[]", "1"},
                {"pingSites.0.addr", IpString(server_ip())},
                {"pingSites.0.name", "local"},
                {"pingSites.0.type", "0"}});
        }
        else if (p.type == "acct" && (txn == "XBL360Login" || txn == "NuXBL360Login"))
        {
          name_ = Get(p.fields, "gamertag", "Player");
          std::string xuid = Get(p.fields, "xuid", "1");
          friend_id_ = ToU64(Get(p.fields, "xuid"));
          uint64_t uid = ToU64(xuid, 1) & 0x7FFFFFFF;
          {
            std::lock_guard lock(state().mutex);
            auto nick = Clean(name_).substr(0, 64);
            if (nick.empty()) friend_id_ = 0;
            if (friend_id_ && state().nicknames[friend_id_] != nick)
            {
              state().nicknames[friend_id_] = nick;
              state().data_dirty = true;
              SaveOrRetry();
            }
            state().names[uid] = name_;
            state().xuids[uid] = xuid;
            if (Get(p.fields, "localProgress") == "1")
              state().progress_clients[uid] = shared_from_this();
          }
          uid_ = uid;
          if (!tunneled_ && IsLoopback(peer_ip()) && REXCVAR_GET(ao2_net_mode) == "steam")
            local_owner = uid;
          char lkey[32];
          std::snprintf(lkey, sizeof(lkey), "AO2LKEY%010llu", (unsigned long long)uid);
          Send("acct", reply,
               {{"TXN", txn},
                {"lkey", lkey},
                {"profileId", std::to_string(uid)},
                {"userId", std::to_string(uid)},
                {"friendService", "1"},
                {"lanInvites", REXCVAR_GET(ao2_net_mode) == "lan" ? "1" : "0"},
                {"nuid", name_},
                {"displayName", name_},
                {"personaName", name_},
                {"entitledGameFeatureWrappers.[]", "0"}});
        }
        else if (p.type == "linv" && REXCVAR_GET(ao2_net_mode) == "lan")
        {
          Send("linv", reply, LanReply(friend_id_, p.fields), true);
        }
        else if (p.type == "frnd")
        {
          Send("frnd", reply, FriendsReply(friend_id_, p.fields));
        }
        else if (p.type == "acct" && txn == "NuLookupUserInfo")
        {
          // MP resolves the inviter by XUID locally after remote Theater GDAT.
          Fields result = {{"TXN", txn}};
          unsigned found = 0;
          {
            std::lock_guard lock(state().mutex);
            auto &st = state();
            const auto count = std::min<uint64_t>(64, ToU64(Get(p.fields, "userInfo.[]")));
            for (unsigned i = 0; i < count; ++i)
            {
              auto key = "userInfo." + std::to_string(i) + ".";
              auto xuid = Get(p.fields, key + "xuid");
              auto number = ToU64(xuid);
              if (!number) continue;
              auto uid = number & 0x7FFFFFFF;
              std::string name;
              if (number == st.inviter_xuid) name = st.inviter_name;
              else if (auto x = st.xuids.find(uid); x != st.xuids.end() && ToU64(x->second) == number)
                name = st.names[uid];
              if (name.empty()) continue;
              auto prefix = "userInfo." + std::to_string(found++) + ".";
              Set(result, prefix + "userName", name);
              Set(result, prefix + "userId", std::to_string(uid));
              Set(result, prefix + "masterUserId", std::to_string(uid));
              Set(result, prefix + "xuid", xuid);
              Set(result, prefix + "namespace", "xbox");
            }
          }
          Set(result, "userInfo.[]", std::to_string(found));
          Send("acct", reply, result);
        }
        else if (p.type == "asso" && txn == "GetAssociations")
        {
          // PlasmaBlock, RecentPartners and Rivals are separate from XAM friends.
          Send("asso", reply,
               {{"TXN", txn},
                {"domainPartition.domain", Get(p.fields, "domainPartition.domain", "eagames")},
                {"domainPartition.subDomain", Get(p.fields, "domainPartition.subDomain", "AO2")},
                {"domainPartition.key", Get(p.fields, "domainPartition.key")},
                {"type", Get(p.fields, "type")},
                {"owner.id", Get(p.fields, "owner.id", "0")},
                {"owner.type", Get(p.fields, "owner.type", "1")},
                {"owner.name", name_},
                {"maxListSize", "100"},
                {"members.[]", "0"}});
        }
        else if (p.type == "acct" && txn == "GetTelemetryToken")
        {
          Send("acct", reply,
               {{"TXN", txn}, {"telemetryToken", ""}, {"enabled", ""}, {"filters", ""}, {"disabled", ""}});
        }
        else if (p.type == "acct" && txn == "GetLockerURL")
        {
          // Every player's game runs its own locker (mask_locker.cpp, the custom masks), so loopback.
          Send("acct", reply,
               {{"TXN", txn},
                {"URL", "http://127.0.0.1:" + std::to_string(ao2::masks::kLockerPort) + "/fileupload/locker2.jsp"}});
        }
        else if (p.type == "acct" && txn == "NuGetEntitlements")
        {
          // Those granted to this player that match the query (a field it leaves out matches all).
          std::string group = Get(p.fields, "groupName"), tag = Get(p.fields, "entitlementTag"),
                      product = Get(p.fields, "productId"), project = Get(p.fields, "projectId");
          Fields out = {{"TXN", txn}};
          size_t n = 0;
          {
            std::lock_guard lock(state().mutex);
            LoadData(state());
            auto it = state().entitlements.find(uid_);
            std::vector<State::Entitlement> available;
            if (it != state().entitlements.end()) available = it->second;
            // Extraction became available to every player a month after release.
            if (product == "OFB-AO3X:18553" &&
                std::none_of(available.begin(), available.end(), [](const auto &e) {
                  return e.product == "OFB-AO3X:18553" && e.tag == "Survival_Mode_360";
                }))
            {
              available.push_back({"Ao2TFD360_survival", "Survival_Mode_360", product, "127880",
                                   "2010-02-15T00:00:00Z"});
            }
            for (size_t i = 0; i < available.size(); ++i)
            {
              const auto &e = available[i];
              if ((!group.empty() && e.group != group) || (!tag.empty() && e.tag != tag) ||
                  (!product.empty() && e.product != product) || (!project.empty() && e.project != project))
              {
                continue;
              }
              std::string pre = "entitlements." + std::to_string(n++) + ".";
              out.emplace_back(pre + "entitlementId", std::to_string(i + 1));
              out.emplace_back(pre + "entitlementTag", e.tag);
              out.emplace_back(pre + "groupName", e.group);
              out.emplace_back(pre + "productId", e.product);
              out.emplace_back(pre + "projectId", e.project);
              out.emplace_back(pre + "userId", std::to_string(uid_));
              out.emplace_back(pre + "grantDate", e.granted);
              out.emplace_back(pre + "terminationDate", "");
              out.emplace_back(pre + "status", "ACTIVE");
              out.emplace_back(pre + "statusReasonCode", "");
              out.emplace_back(pre + "version", "0");
            }
          }
          out.insert(out.begin() + 1, {"entitlements.[]", std::to_string(n)});
          Send("acct", reply, out);
        }
        else if (p.type == "acct" && txn == "NuGrantEntitlement")
        {
          State::Entitlement e{Clean(Get(p.fields, "groupName")), Clean(Get(p.fields, "entitlementTag")),
                               Clean(Get(p.fields, "productId")), Clean(Get(p.fields, "projectId")), UtcNow()};
          if (uid_ && !e.tag.empty())
          {
            std::lock_guard lock(state().mutex);
            LoadData(state());
            auto &list = state().entitlements[uid_];
            if (std::none_of(list.begin(), list.end(),
                             [&](const auto &x) { return x.group == e.group && x.tag == e.tag; }))
            {
              list.push_back(e);
              state().data_dirty = true;
              Log("FESL[\"%s\"]: entitlement %s/%s granted (%zu)", name_.c_str(), e.group.c_str(), e.tag.c_str(),
                  list.size());
            }
            SaveOrRetry();
          }
          Send("acct", reply, {{"TXN", txn}});
        }
        else if (auto result = Progress(p, uid_); !result.empty())
        {
          Send(p.type, reply, result);
          // The match host also submits each guest's counters. Forward only
          // that owner's block to tunnels that negotiated local persistence.
          if (txn == "UpdateStats")
          {
            for (uint64_t i = 0; i < std::min<uint64_t>(16, ToU64(Get(p.fields, "u.[]"))); ++i)
            {
              auto prefix = "u." + std::to_string(i) + ".";
              auto owner = ToU64(Get(p.fields, prefix + "o"), uid_);
              if (owner == uid_) continue;
              std::shared_ptr<Conn> guest;
              {
                std::lock_guard lock(state().mutex);
                auto it = state().progress_clients.find(owner);
                if (it != state().progress_clients.end()) guest = it->second.lock();
              }
              if (!guest) continue;
              Fields update = {{"TXN", txn}, {"u.[]", "1"}};
              for (auto &[key, value] : p.fields)
                if (key.starts_with(prefix)) update.emplace_back("u.0." + key.substr(prefix.size()), value);
              guest->Send("mprg", 0x80000000, update, true);
            }
          }
        }
        else
        {
          // With its fields: what the game expects can be told from them.
          Log("FESL: unhandled %s %s, echoing (%s)", p.type.c_str(), txn.c_str(), Describe(p.fields).c_str());
          Send(p.type, reply, {{"TXN", txn}});
        }
      }

      uint64_t friend_id_ = 0;
      uint64_t uid_ = 0; // userId of the login (XBL360Login / NuXBL360Login)
    };

    // ---------------------------------------------------------------------
    // Theater: lobby
    // ---------------------------------------------------------------------

    std::atomic<uint32_t> mp_server{0};
    std::vector<uint32_t> mp_guests; // under state().mutex

    // One return stream per local Theater client. FESL, career data and
    // account state remain local. The remote host owns the match roster.
    class RemoteTheater final : public Conn
    {
      std::weak_ptr<Conn> client_;
      std::atomic<bool> stopped_{false};
    public:
      const uint32_t local_gid, host_gid;
      const uint64_t owner;
      RemoteTheater(SOCKET s, std::weak_ptr<Conn> client, uint32_t local, uint32_t host, uint64_t uid)
          : Conn(s, "STEAM-MP"), client_(client), local_gid(local), host_gid(host), owner(uid) {}
      void Stop()
      {
        stopped_ = true;
        shutdown(socket_, 2);
      }
      void OnPacket(const Packet &p) override
      {
        if (stopped_ || peer_ip() != mp_server || p.type == "CONN" || p.type == "USER" || p.type == "PING")
          return;
        if (auto client = client_.lock(); client && !client->closed())
        {
          if (p.type == "mprg")
          {
            ReceiveGuestStats(p.fields, owner);
            return;
          }
          Fields fields = p.fields;
          if (local_gid && ToU64(Get(fields, "GID")) == host_gid)
            Set(fields, "GID", std::to_string(local_gid));
          client->Send(p.type, p.flags, fields);
#ifdef AO2_STEAM
          if (p.type == "PLVT" && steam::MpRunning()) steam::LeaveMpRoom();
#endif
        }
      }
    };

    class TheaterConn : public Conn
    {
    public:
      explicit TheaterConn(SOCKET s) : Conn(s, "THEATER") {}

      bool SendT(const std::string &type, const Fields &fields, const char (&status)[5])
      {
        return Send(type, Tag(status), fields);
      }

      uint64_t uid() const { return uid_; }

    protected:
      void KeepAlive() override { Send("PING", 0, {{"TID", "0"}}, true); }

      // A Theater connection hosts at most one room. Detach it under
      // the lobby lock, then answer outstanding requests without that lock.
      void RemoveHostedGame(uint32_t gid)
      {
        if (!gid || gid != gid_)
          return;
        auto &st = state();
        Game removed;
        {
          std::lock_guard lock(st.mutex);
          auto it = st.games.find(gid);
          if (it == st.games.end() || it->second.host.get() != this)
            return;
          removed = std::move(it->second);
          st.games.erase(it);
          gid_ = 0;
        }
        Log("removing game %u (%zu pending)", gid, removed.pending.size());
        for (auto &[pid, weak] : removed.pending)
        {
          auto client = weak.lock();
          if (client && client.get() != this && !client->closed())
            client->SendT("EGEG", {{"TID", "0"}, {"LID", "1"}, {"GID", std::to_string(gid)}, {"REASON", "0"}},
                          "jden");
        }
      }

      void CancelEntry(Game &game, uint32_t pid = 0)
      {
        std::erase_if(game.pending, [&](const auto &entry) {
          return (!pid || entry.first == pid) && entry.second.lock().get() == this;
        });
      }

      void OnClose() override
      {
        if (remote_) remote_->Stop();
        RemoveHostedGame(gid_);
        std::lock_guard lock(state().mutex);
        std::erase_if(state().theater_clients, [this](const auto &entry) {
          auto client = entry.second.lock();
          return !client || client.get() == this;
        });
        for (auto &[gid, game] : state().games)
        {
          std::erase_if(game.players, [&](const Player &pl) { return pl.connection.lock().get() == this; });
          CancelEntry(game);
        }
      }

      std::shared_ptr<TheaterConn> self()
      {
        return std::static_pointer_cast<TheaterConn>(shared_from_this());
      }

      // The address `viewer` can reach `player` at: the address the server
      // sees the player at; for a player on the server's own machine
      // (loopback), wherever the viewer found the server; for two players
      // behind one NAT (the server sees both at the same address), the
      // player's own address from its XNADDR, since a router seldom forwards
      // its public address back inside.
      static uint32_t PlayerIpFor(const TheaterConn &player, const TheaterConn &viewer)
      {
        uint32_t ip = player.peer_ip();
        if (IsLoopback(ip))
        {
          return viewer.server_ip();
        }
        const auto own_ip = player.own_ip_.load();
        if (ip == viewer.peer_ip() && own_ip && &player != &viewer)
        {
          return own_ip;
        }
        return ip;
      }

      Fields Summary(const Game &game, const std::string &tid)
      {
        uint32_t host_ip = PlayerIpFor(*game.host, *this);
        Fields d = {{"TID", tid},
                    {"LID", "1"},
                    {"GID", std::to_string(game.gid)},
                    {"HN", game.host->name()},
                    {"HU", std::to_string(game.host->uid())},
                    {"N", Get(game.fields, "NAME", game.host->name())},
                    {"I", IpString(host_ip)},
                    {"P", Get(game.fields, "PORT", "1000")},
                    {"JP", std::to_string(game.Joined())},
                    {"QP", "0"},
                    {"AP", std::to_string(game.Joined())},
                    {"MP", Get(game.fields, "MAX-PLAYERS", "2")},
                    {"PL", "XBOX360"},
                    {"TYPE", Get(game.fields, "TYPE", "G")},
                    {"J", "O"},
                    {"F", "0"},
                    {"NF", "0"},
                    {"PW", "0"}};
        for (const auto &[k, v] : game.fields)
        {
          if (k.rfind("B-", 0) == 0 || k == "XB360SESS")
          {
            d.emplace_back(k, v);
          }
        }
        auto grant = game.invited.find(uid_);
        if (grant != game.invited.end() && grant->second.lock().get() == this)
          Set(d, "B-U-Private", "false");
        return d;
      }

      void OnIdle() override
      {
        if (remote_ && (remote_->peer_ip() != mp_server.load() || remote_->closed()))
        {
          remote_->Stop();
          remote_.reset();
        }
      }

      struct BrowserRoom
      {
        uint64_t lobby;
        uint32_t gid, ip;
      };
      std::map<uint32_t, BrowserRoom> browser_;
      uint32_t next_browser_gid_ = 0x40000000;
      uint32_t selected_ = 0, target_ = 0;

#ifdef AO2_STEAM
      // This reader is dedicated to one local Theater connection. Steam
      // pumps callbacks on its own thread while we wait for a fresh list.
      void BrowseSteam(const Fields &filters, const std::string &tid, std::vector<Fields> &found)
      {
        if (!steam::Refreshing()) steam::RefreshLobbies();
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (steam::Refreshing() && std::chrono::steady_clock::now() < until)
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        auto rooms = steam::Lobbies();
        std::stable_sort(rooms.begin(), rooms.end(), [](const auto &a, const auto &b) {
          return steam::QuickScore(a) < steam::QuickScore(b);
        });
        const bool quick = steam::NativeQuickSearch();
        auto old = std::move(browser_);
        browser_.clear();
        for (const auto &r : rooms)
        {
          if (!r.versus || r.own || r.is_private || r.in_game || r.build != steam::kProtocol ||
              !steam::IsVirtual(r.host_ip) || r.players < 1 || r.max > 12 || r.players >= r.max ||
              r.name.empty() || r.name.size() > 64 || r.name.find_first_of("\r\n") != std::string::npos ||
              r.rules.size() > 3800 || r.rules.find('\r') != std::string::npos) continue;
          Fields attributes;
          for (size_t pos = 0, end; (end = r.rules.find('\n', pos)) != std::string::npos; pos = end + 1)
          {
            auto line = r.rules.substr(pos, end - pos);
            auto eq = line.find('=');
            if (eq == std::string::npos || eq > 64 || line.size() - eq > 257) continue;
            auto key = line.substr(0, eq);
            if (key == "GID" || key == "HU" || key == "B-version" || key.starts_with("B-U-"))
              Set(attributes, key, line.substr(eq + 1));
          }
          auto gid = ToU64(Get(attributes, "GID"));
          if (!gid || gid > 0xFFFFFFFFull || PrivateGame(attributes)) continue;
          if (Get(attributes, "B-U-Mode").empty()) Set(attributes, "B-U-Mode", "VERSUS");
          bool match = true;
          for (const auto &[key, value] : filters)
          {
            if (!key.starts_with("FILTER-ATTR-U-") || value.empty() || value == "*" || value == "-1") continue;
            auto actual = Get(attributes, "B-" + key.substr(std::string_view("FILTER-ATTR-").size()));
            if (!actual.empty() && actual != value) match = false;
          }
          const auto minimum = Get(filters, "FILTER-MIN-SIZE");
          if (!match || (minimum != "-1" && ToU64(minimum) > uint64_t(r.max - r.players))) continue;
          uint32_t id = 0;
          for (const auto &[prev, room] : old)
            if (room.lobby == r.id && room.gid == gid) id = prev;
          if (!id) id = next_browser_gid_++;
          browser_[id] = {r.id, uint32_t(gid), r.host_ip};
          Set(attributes, "GID", std::to_string(id));
          auto players = std::to_string(r.players);
          Fields row = {{"TID", tid}, {"LID", Get(filters, "LID", "1")}, {"HN", r.name}, {"N", r.name},
                        {"I", IpString(r.host_ip)}, {"P", "1000"}, {"JP", players}, {"QP", "0"},
                        {"AP", players}, {"MP", std::to_string(r.max)}, {"PL", "XBOX360"}, {"TYPE", "G"},
                        {"J", "O"}, {"F", "0"}, {"NF", "0"}, {"PW", "0"}};
          row.insert(row.end(), attributes.begin(), attributes.end());
          found.push_back(std::move(row));
          if (quick) break;
        }
        Log("Steam Browse: %zu matches", browser_.size());
      }
#endif

      bool ForwardMp(const Packet &p)
      {
        if (tunneled_ || !IsLoopback(peer_ip()) || p.type == "CONN" || p.type == "USER" || p.type == "PING")
          return false;
        OnIdle();
        auto fail = [&]() {
          SendT(p.type, {{"TID", Get(p.fields, "TID", "0")}}, "ngam");
          return true;
        };
#ifdef AO2_STEAM
        if (steam::MpRunning() && !gid_)
        {
          // An older host may lack auto-entry metadata. In that case
          // Browse still lists its private game over the selected tunnel.
          const bool fallback = steam::MpEntryState() == steam::MpEntry::Failed;
          if (((p.type == "GLST" && !fallback) || p.type == "CGAM") && (selected_ || mp_server))
          {
            if (remote_) remote_->Stop();
            remote_.reset();
            selected_ = target_ = 0;
            if (mp_server) steam::LeaveMpRoom();
            return false;
          }
          if (selected_ && (!mp_server || !browser_.contains(selected_) ||
                            browser_.at(selected_).ip != mp_server))
          {
            if (remote_) remote_->Stop();
            remote_.reset();
            selected_ = target_ = 0;
          }
          auto id = ToU64(Get(p.fields, "GID"));
          if ((p.type == "GDAT" || p.type == "EGAM") && id >= 0x40000000 && id <= 0xFFFFFFFFull)
          {
            auto it = browser_.find(uint32_t(id));
            if (it == browser_.end()) return fail();
            const auto &room = it->second;
            if (!steam::JoinFromBrowser(room.lobby) || mp_server != room.ip) return fail();
            if (remote_ && remote_->local_gid != id)
            {
              remote_->Stop();
              remote_.reset();
            }
            selected_ = uint32_t(id);
            target_ = room.gid;
          }
        }
#endif
        uint32_t ip = mp_server.load();
        if (!ip || gid_) return false;
        if (p.type == "CGAM") return fail();
        if (!remote_)
        {
          sockaddr_in a = {};
          a.sin_family = AF_INET;
          a.sin_addr.s_addr = ip;
          a.sin_port = htons(kTheaterPort);
          SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
          if (s == INVALID_SOCKET) return fail();
          if (connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0)
          {
            closesocket(s);
            return fail();
          }
          remote_ = std::make_shared<RemoteTheater>(s, self(), selected_, target_, uid_);
          remote_->Send("CONN", 0x40000000, {{"PROT", "2"}, {"PROD", "ao3-360"}, {"TID", "1"}});
          remote_->Send("USER", 0x40000000, {{"NAME", name_}, {"LKEY", "AO2LKEY" + std::to_string(uid_)},
                                             {"localProgress", "1"}, {"TID", "2"}});
          std::thread([r = remote_] { r->Run(); }).detach();
        }
        Fields fields = p.fields;
        if (selected_ && ToU64(Get(fields, "GID")) == selected_)
          Set(fields, "GID", std::to_string(target_));
        if (p.type == "EGAM")
        {
          std::lock_guard lock(state().mutex);
          auto x = state().xuids.find(uid_);
          if (x != state().xuids.end()) Set(fields, "R-U-XUID", x->second);
          // MP sends USER after resolving the invite, without GID or XUID.
          // Preserve the exact host identity even when gamertags collide.
          if (!ToU64(Get(fields, "GID")) && state().inviter_xuid &&
              Get(fields, "USER") == state().inviter_name)
            Set(fields, "XUID", std::to_string(state().inviter_xuid));
        }
        if (!remote_->Send(p.type, p.flags, fields)) return fail();
        return true;
      }

      void OnPacket(const Packet &p) override
      {
        if (ForwardMp(p)) return;
        const Fields &f = p.fields;
        std::string tid = Get(f, "TID", "0");
        const std::string &t = p.type;
        auto &st = state();

        if (t == "CONN")
        {
          Send("CONN", 0,
               {{"TID", tid},
                {"TIME", std::to_string(std::time(nullptr))},
                {"activityTimeoutSecs", "0"},
                {"PROT", Get(f, "PROT", "2")}});
        }
        else if (t == "USER")
        {
          // LKEY = "AO2LKEY<userId>" (FESL login).
          std::string lkey = Get(f, "LKEY");
          size_t at = lkey.rfind("LKEY");
          uid_ = at == std::string::npos ? 0 : ToU64(lkey.substr(at + 4));
          {
            std::lock_guard lock(st.mutex);
            auto it = st.names.find(uid_);
#ifdef AO2_STEAM
            if (uid_ && !tunneled_ && steam::MpRunning() && Get(f, "localProgress") == "1" &&
                std::find(mp_guests.begin(), mp_guests.end(), peer_ip()) != mp_guests.end())
              st.progress_clients[uid_] = self();
#endif
            if (uid_ && it != st.names.end())
              st.theater_clients[uid_] = self();
            name_ = Get(f, "NAME");
            if (name_.empty())
            {
              name_ = it != st.names.end() ? it->second : "user" + std::to_string(uid_);
            }
          }
          Send("USER", 0, {{"TID", tid}, {"NAME", name_}, {"CID", ""}});
        }
        else if (t == "PING")
        {
        }
        else if (t == "LLST")
        {
          size_t count;
          {
            std::lock_guard lock(st.mutex);
            count = st.games.size();
          }
#ifdef AO2_STEAM
          if (steam::MpRunning() && IsLoopback(peer_ip()) && !tunneled_ && !gid_ && !count)
          {
            std::vector<Fields> rows;
            BrowseSteam(f, tid, rows);
            count = rows.size();
          }
#endif
          Send("LLST", 0, {{"TID", tid}, {"NUM-LOBBIES", "1"}});
          Send("LDAT", 0,
               {{"TID", tid},
                {"FAVORITE-GAMES", "0"},
                {"FAVORITE-PLAYERS", "0"},
                {"LID", "1"},
                {"LOCALE", "en_US"},
                {"MAX-GAMES", "10000"},
                {"NAME", "ao2eu360"},
                {"NUM-GAMES", std::to_string(count)},
                {"PASSING", std::to_string(count)}});
        }
        else if (t == "PCNT")
        {
          int players = 0;
          {
            std::lock_guard lock(st.mutex);
            for (const auto &[gid, g] : st.games)
            {
              players += g.Joined();
            }
          }
#ifdef AO2_STEAM
          if (steam::MpRunning() && IsLoopback(peer_ip()) && !tunneled_ && !gid_)
            for (const auto &room : steam::Lobbies())
              if (room.versus && room.build == steam::kProtocol && !room.own && !room.is_private &&
                  room.players > 0 && room.players <= 12) players += room.players;
#endif
          Send("PCNT", 0, {{"TID", tid}, {"LID", Get(f, "LID", "1")}, {"COUNT", std::to_string(players)}});
        }
        else if (t == "CGAM")
        {
          RemoveHostedGame(gid_);
          Game game;
          game.host = self();
          game.fields = f;
          {
            std::lock_guard lock(st.mutex);
            game.gid = st.next_gid++;
            gid_ = game.gid;
            st.games[game.gid] = game;
          }
          Log("game %u created by %s", game.gid, name_.c_str());
          Send("CGAM", 0,
               {{"TID", tid},
                {"LID", "1"},
                {"GID", std::to_string(game.gid)},
                {"MAX-PLAYERS", Get(f, "MAX-PLAYERS", "2")},
                {"EKEY", "AO2EKEY"},
                {"UGID", Get(f, "UGID")},
                {"SECRET", Get(f, "SECRET")},
                {"JOIN", "O"},
                {"J", "O"},
                {"ISXBL", "1"}});
        }
        else if (t == "UGAM")
        {
          std::lock_guard lock(st.mutex);
          auto it = st.games.find(gid_);
          if (it != st.games.end())
          {
            for (const auto &[k, v] : f)
            {
              Set(it->second.fields, k, v);
            }
          }
          // No reply expected.
        }
        else if (t == "UBRA")
        {
          Send("UBRA", 0, {{"TID", tid}});
        }
        else if (t == "RGAM")
        {
          RemoveHostedGame(uint32_t(ToU64(Get(f, "GID"), gid_)));
          Send("RGAM", 0, {{"TID", tid}});
        }
        else if (t == "GLST")
        {
          bool not_private = Get(f, "FILTER-NOT-PRIVATE") == "1";
          std::vector<Fields> found;
          {
            std::lock_guard lock(st.mutex);
            for (const auto &[gid, g] : st.games)
            {
              uint64_t max = ToU64(Get(g.fields, "MAX-PLAYERS", "2"), 2);
              auto grant = g.invited.find(uid_);
              const bool invited = grant != g.invited.end() && grant->second.lock().get() == this;
              if (g.host.get() == this || g.host->closed() || uint64_t(g.Joined()) >= max ||
                  (not_private && !invited && PrivateGame(g.fields) &&
                   std::find(mp_guests.begin(), mp_guests.end(), peer_ip()) == mp_guests.end()))
              {
                continue;
              }
              found.push_back(Summary(g, tid));
            }
          }
#ifdef AO2_STEAM
          if (steam::MpRunning() && IsLoopback(peer_ip()) && !tunneled_ && !gid_ && !LocalMpRoom().gid)
            BrowseSteam(f, tid, found);
#endif
          std::string n = std::to_string(found.size());
          Send("GLST", 0,
               {{"TID", tid},
                {"LID", Get(f, "LID", "1")},
                {"LOBBY-NUM-GAMES", n},
                {"LOBBY-MAX-GAMES", "10000"},
                {"FAVORITE-GAMES", "0"},
                {"FAVORITE-PLAYERS", "0"},
                {"NUM-GAMES", n}});
          for (const auto &d : found)
          {
            Send("GDAT", 0, d);
          }
        }
        else if (t == "GDAT")
        {
          uint32_t gid = uint32_t(ToU64(Get(f, "GID")));
          Fields d, det;
          std::vector<Player> players;
          {
            std::lock_guard lock(st.mutex);
            if (!gid && !Get(f, "XUID").empty())
            {
              // After an accepted invite (The 40th Day): the game that player hosts.
              gid = GameOfHost(Get(f, "XUID"));
              Log("%s asks for the game hosted by XUID %s: %u", name_.c_str(), Get(f, "XUID").c_str(), gid);
            }
            auto it = st.games.find(gid);
            if (it != st.games.end())
            {
              d = Summary(it->second, tid);
              // MP uses this invite lookup to choose the executable. Extraction
              // runs in Versus too. Keep the actual room mode for list searches.
              if (!Get(f, "XUID").empty() && Get(d, "B-U-Mode") == "EXTRACTION")
                Set(d, "B-U-Mode", "VERSUS");
              det = {{"TID", tid}, {"LID", "1"}, {"GID", std::to_string(gid)}, {"UGID", Get(it->second.fields, "UGID")}};
              players = it->second.players;
            }
          }
          if (d.empty())
          {
            SendT("GDAT", {{"TID", tid}}, "ngam");
          }
          else
          {
            // The client waits for GDET and AP players (PDAT).
            Set(d, "AP", std::to_string(players.size()));
            Send("GDAT", 0, d);
            Send("GDET", 0, det);
            for (const Player &pl : players)
            {
              Send("PDAT", 0,
                   {{"TID", tid},
                    {"LID", "1"},
                    {"GID", std::to_string(gid)},
                    {"PID", std::to_string(pl.pid)},
                    {"NAME", pl.name},
                    {"UID", std::to_string(pl.uid)}});
            }
          }
        }
        else if (t == "EGAM")
        {
          EnterGame(f, tid);
        }
        else if (t == "EGRS")
        {
          AnswerEnter(f, tid);
        }
        else if (t == "ECNL")
        {
          {
            const auto gid = ToU64(Get(f, "GID"));
            const auto pid = uint32_t(ToU64(Get(f, "PID")));
            std::lock_guard lock(st.mutex);
            for (auto &[id, game] : st.games)
              if (!gid || gid == id)
                CancelEntry(game, pid);
          }
          Send("ECNL", 0, {{"TID", tid}, {"LID", Get(f, "LID", "1")}, {"GID", Get(f, "GID", "0")}});
        }
        else if (t == "PENT")
        {
          Send("PENT", 0, {{"TID", tid}, {"PID", Get(f, "PID", "0")}});
        }
        else if (t == "PLVT")
        {
          {
            std::lock_guard lock(st.mutex);
            auto it = st.games.find(uint32_t(ToU64(Get(f, "GID"), gid_)));
            if (it != st.games.end())
            {
              const auto pid = ToU64(Get(f, "PID"));
              const bool host = it->second.host.get() == this;
              std::erase_if(it->second.players, [&](const Player &pl) {
                return pl.pid == pid && (host || pl.connection.lock().get() == this);
              });
            }
          }
          Send("PLVT", 0, {{"TID", tid}});
        }
        else
        {
          Log("THEATER: unhandled %s, echoing TID", t.c_str());
          Send(t, 0, {{"TID", tid}});
        }
      }

      // The game hosted by the player with this XUID (decimal), 0 = none.
      // Under the state mutex.
      static uint32_t GameOfHost(const std::string &xuid)
      {
        auto &st = state();
        for (const auto &[id, g] : st.games)
        {
          auto x = g.host ? st.xuids.find(g.host->uid()) : st.xuids.end();
          if (x != st.xuids.end() && ToU64(xuid) && ToU64(x->second) == ToU64(xuid) && !g.host->closed())
          {
            return id;
          }
        }
        return 0;
      }

      // EGAM: ack, then the host gets EGRQ (also for its own entry).
      void EnterGame(const Fields &f, const std::string &tid)
      {
        auto &st = state();
        uint32_t gid = uint32_t(ToU64(Get(f, "GID")));
        std::shared_ptr<TheaterConn> host;
        uint32_t pid = 0;
        std::string xuid;
        {
          std::vector<uint8_t> own = Base64Decode(Get(f, "R-XNADDR"));
          if (own.size() == 36)
          {
            uint32_t ip;
            std::memcpy(&ip, own.data(), sizeof(ip));
            own_ip_ = ip;
          }
          std::lock_guard lock(st.mutex);
          if (!gid && !Get(f, "XUID").empty())
          {
            // Joining from an invite (the first game): no GID, but the
            // inviter's XUID (TYPE=G, then TYPE=P) - the game that player hosts.
            gid = GameOfHost(Get(f, "XUID"));
            Log("%s enters game %u by its host's XUID (invite)", name_.c_str(), gid);
          }
          if (!gid && Get(f, "XUID").empty() && !Get(f, "USER").empty())
          {
            auto name = Get(f, "USER");
            for (const auto &[id, game] : st.games)
              if (game.host && !game.host->closed() && PlayerName(game.host->name()) == PlayerName(name))
              {
                if (gid) { gid = 0; break; }
                gid = id;
              }
          }
          if (!gid)
          {
            gid = gid_;
          }
          auto it = st.games.find(gid);
          if (it != st.games.end())
          {
            host = it->second.host;
            if (host.get() == this)
            {
              it->second.xnaddr = Get(f, "R-XNADDR");
            }
            CancelEntry(it->second);
            pid = st.next_pid++;
            it->second.pending[pid] = self();
          }
          auto x = st.xuids.find(uid_);
          xuid = x != st.xuids.end() ? x->second : Get(f, "R-U-XUID", "0");
        }
        if (!host)
        {
          SendT("EGAM", {{"TID", tid}, {"LID", "1"}, {"GID", std::to_string(gid)}}, "ngam");
          return;
        }
        Send("EGAM", 0, {{"TID", tid}, {"LID", "1"}, {"GID", std::to_string(gid)}});

        // Where the host finds this player: the address the server sees it at.
        uint32_t ip = host.get() == this ? local_ip() : PlayerIpFor(*this, *host);
        std::string ip_text = IpString(ip);
        std::string port = Get(f, "PORT", "1000");
        char ticket[16];
        std::snprintf(ticket, sizeof(ticket), "%010u", pid);
        Fields req = {{"TID", "0"},
                      {"NAME", name_},
                      {"UID", std::to_string(uid_)},
                      {"XUID", xuid},
                      {"PID", std::to_string(pid)},
                      {"TICKET", ticket},
                      {"IP", ip_text},
                      {"PORT", port},
                      {"INT-IP", ip_text},
                      {"INT-PORT", Get(f, "R-INT-PORT", port)},
                      {"PTYPE", Get(f, "PTYPE", "P")},
                      {"R-XNADDR", host.get() == this ? Get(f, "R-XNADDR") : RewriteXnAddr(Get(f, "R-XNADDR"), ip)},
                      {"LID", "1"},
                      {"GID", std::to_string(gid)}};
        for (const auto &[k, v] : f)
        {
          if (k.rfind("R-U-", 0) == 0 || k.rfind("R-USER", 0) == 0)
          {
            req.emplace_back(k, v);
          }
        }
        host->Send("EGRQ", 0, req);
      }

      // EGRS from the host: EGEG (or a refusal) to the player.
      void AnswerEnter(const Fields &f, const std::string &tid)
      {
        auto &st = state();
        uint32_t pid = uint32_t(ToU64(Get(f, "PID")));
        std::shared_ptr<TheaterConn> joiner;
        Game game;
        bool have_game = false, full = false;
        {
          std::lock_guard lock(st.mutex);
          auto it = st.games.find(gid_);
          if (it != st.games.end())
          {
            auto &g = it->second;
            auto request = g.pending.extract(pid);
            if (!request.empty()) joiner = request.mapped().lock();
            if (joiner && joiner->closed()) joiner.reset();
            if (joiner && Get(f, "ALLOWED", "1") == "1")
            {
              auto same = [&](const Player &pl) { return pl.uid == joiner->uid(); };
              auto max_players = ToU64(Get(g.fields, "MAX-PLAYERS", "2"), 2);
              full = joiner != g.host && uint64_t(g.Joined()) >= max_players &&
                     std::none_of(g.players.begin(), g.players.end(), same);
              if (!full)
              {
                std::erase_if(g.players, same);
                g.players.push_back({pid, joiner->uid(), joiner->name(), joiner});
              }
            }
            game = it->second;
            have_game = true;
          }
        }
        Send("EGRS", 0, {{"TID", tid}});
        if (!joiner || !have_game)
        {
          return;
        }
        std::string gid = std::to_string(game.gid);
        if (full || Get(f, "ALLOWED", "1") != "1")
        {
          joiner->SendT("EGEG", {{"TID", "0"}, {"LID", "1"}, {"GID", gid}, {"REASON", Get(f, "REASON", "0")}},
                        "jden");
          Log(full ? "host %s full, refused %s (reason %s)" : "host %s refused %s (reason %s)", name_.c_str(), joiner->name().c_str(),
              Get(f, "REASON", "0").c_str());
          return;
        }
        uint32_t host_ip = PlayerIpFor(*game.host, *joiner);
        std::string host_ip_text = IpString(host_ip);
        std::string port = Get(game.fields, "PORT", "1000");
        char ticket[16];
        std::snprintf(ticket, sizeof(ticket), "%010u", pid);
        joiner->Send("EGEG", 0,
                     {{"TID", "0"},
                      {"PL", "xbox360"},
                      {"TICKET", ticket},
                      {"PID", std::to_string(pid)},
                      {"HUID", std::to_string(uid_)},
                      {"I", host_ip_text},
                      {"P", port},
                      {"INT-IP", host_ip_text},
                      {"INT-PORT", Get(game.fields, "INT-PORT", port)},
                      {"EKEY", "AO2EKEY"},
                      {"UGID", Get(game.fields, "UGID")},
                      {"SECRET", Get(game.fields, "SECRET")},
                      {"XNADDR", joiner.get() == this ? game.xnaddr : RewriteXnAddr(game.xnaddr, host_ip)},
                      {"XB360SESS", Get(game.fields, "XB360SESS")},
                      {"LID", "1"},
                      {"GID", gid}});
        if (joiner.get() != this)
        {
          Log("%s joined %s's game %s (host at %s)", joiner->name().c_str(), name_.c_str(), gid.c_str(),
              host_ip_text.c_str());
        }
      }

    private:
      uint64_t uid_ = 0;
      std::shared_ptr<RemoteTheater> remote_;
      uint32_t gid_ = 0;
      std::atomic<uint32_t> own_ip_{0}; // the address in the player's own XNADDR (EGAM)
    };

    // ---------------------------------------------------------------------
    // FriendsReply holds the lobby lock. Bind access to the live Theater
    // connection, just like LAN invitations. Never persist it in contacts.
    std::shared_ptr<TheaterConn> OnlinePlayer(uint64_t xuid)
    {
      auto &st = state();
      auto uid = xuid & 0x7FFFFFFF;
      auto x = st.xuids.find(uid);
      auto it = st.theater_clients.find(uid);
      if (!uid || x == st.xuids.end() || ToU64(x->second) != xuid || it == st.theater_clients.end()) return {};
      auto client = it->second.lock();
      return client && !client->closed() && client->uid() == uid ? client : nullptr;
    }

    Fields LanReply(uint64_t self, const Fields &request)
    {
      auto &st = state();
      std::lock_guard lock(st.mutex);
      auto guest = OnlinePlayer(self);
      if (!guest) return {};
      const auto action = Get(request, "TXN");
      const auto id = ToU64(Get(request, "id"));
      for (auto &[gid, game] : st.games)
      {
        auto it = game.offers.find(guest->uid());
        if (it == game.offers.end() || it->second.guest.lock() != guest ||
            (action != "Poll" && it->second.id != id)) continue;
        const auto offer = it->second;
        if (offer.expires <= std::chrono::steady_clock::now() || game.host->closed() ||
            uint64_t(game.Joined()) >= ToU64(Get(game.fields, "MAX-PLAYERS"), 2) ||
            std::any_of(game.players.begin(), game.players.end(),
                        [&](const Player &p) { return p.uid == guest->uid(); }))
        {
          game.offers.erase(it);
          continue;
        }
        Fields result{{"id", std::to_string(offer.id)}, {"name", Clean(game.host->name())}};
        if (action == "Poll") return result;
        game.offers.erase(it);
        if (action != "Accept") return {};
        auto xuid = st.xuids.find(game.host->uid());
        auto session = Get(game.fields, "XB360SESS");
        if (xuid == st.xuids.end() || !ToU64(xuid->second) || !ToU64(session) ||
            Base64Decode(game.xnaddr).size() != 36) return {};
        game.invited[guest->uid()] = guest;
        result.emplace_back("xuid", xuid->second);
        result.emplace_back("session", session);
        result.emplace_back("address", RewriteXnAddr(game.xnaddr, guest->server_ip()));
        Log("LAN invite accepted: game %u by %s", gid, guest->name().c_str());
        return result;
      }
      return {};
    }

    std::string InviteToMatch(uint64_t self, uint64_t target)
    {
      auto host = OnlinePlayer(self);
      if (!host || self == target) return "noMatch";
      for (auto &[gid, game] : state().games)
      {
        if (game.host != host || Get(game.fields, "B-U-Mode") == "CAMPAIGN") continue;
        if (uint64_t(game.Joined()) >= ToU64(Get(game.fields, "MAX-PLAYERS"), 2)) return "matchFull";
        auto guest = OnlinePlayer(target);
        if (!guest) return "notOnline";
        for (auto &player : game.players)
          if (player.uid == guest->uid()) return "alreadyJoined";
        game.invited[guest->uid()] = guest;
        return "invited";
      }
      return "noMatch";
    }

    std::string MatchInvitation(uint64_t self)
    {
      auto guest = OnlinePlayer(self);
      if (!guest) return {};
      for (auto &[gid, game] : state().games)
      {
        auto it = game.invited.find(guest->uid());
        if (it == game.invited.end() || it->second.lock() != guest || game.host->closed() ||
            uint64_t(game.Joined()) >= ToU64(Get(game.fields, "MAX-PLAYERS"), 2)) continue;
        if (std::none_of(game.players.begin(), game.players.end(),
                         [&](const Player &p) { return p.uid == guest->uid(); }))
          return Clean(game.host->name());
      }
      return {};
    }

    // ---------------------------------------------------------------------
    // Messenger: presence (accepted, otherwise ignored)
    // ---------------------------------------------------------------------

    class MessengerConn : public Conn
    {
    public:
      explicit MessengerConn(SOCKET s) : Conn(s, "MESSENGER") {}

    protected:
      void OnPacket(const Packet &p) override
      {
        if (p.type == "AUTH")
        {
          Send("AUTH", 0, {{"TITL", "Army of Two: The 40th Day"}, {"ID", Get(p.fields, "ID", "1")}});
        }
        else if (p.type != "PING")
        {
          Send(p.type, 0, {{"ID", Get(p.fields, "ID", "0")}});
        }
      }
    };

    // ---------------------------------------------------------------------
    // Listeners
    // ---------------------------------------------------------------------

    SOCKET OpenListener(uint16_t port, uint16_t *assigned = nullptr)
    {
      SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(port);
      addr.sin_addr.s_addr = INADDR_ANY;
#ifndef _WIN32
      int reuse = 1; // restart while old connections are in TIME_WAIT
      if (s != INVALID_SOCKET)
      {
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
      }
#endif
      if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
          listen(s, 16) != 0)
      {
        Log("ERROR: cannot listen on TCP %u (error %d) - is another server running?", port, WSAGetLastError());
        if (s != INVALID_SOCKET)
        {
          closesocket(s);
        }
        return INVALID_SOCKET;
      }
      if (assigned)
      {
        socklen_t len = sizeof(addr);
        if (getsockname(s, reinterpret_cast<sockaddr *>(&addr), &len) != 0)
        {
          closesocket(s);
          return INVALID_SOCKET;
        }
        *assigned = port = ntohs(addr.sin_port);
      }
      Log("listening on TCP %u", port);
      return s;
    }

    template <typename T>
    void AcceptClients(SOCKET s, bool loopback_only)
    {
      std::thread([s, loopback_only]() {
        while (true)
        {
          sockaddr_in peer{};
          socklen_t len = sizeof(peer);
          SOCKET c = accept(s, reinterpret_cast<sockaddr *>(&peer), &len);
          if (c == INVALID_SOCKET)
          {
            Log("accept failed (error %d)", WSAGetLastError());
            break;
          }
          // Steam forwards accepted peers from virtual addresses in 127.64.0.0/10.
          if (loopback_only && (ntohl(peer.sin_addr.s_addr) >> 24) != 127)
          {
            closesocket(c);
            continue;
          }
          int nodelay = 1;
          setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
          auto conn = std::make_shared<T>(c);
          std::thread([conn]() { conn->Run(); }).detach();
        }
        closesocket(s);
      }).detach();
    }

    // LAN discovery: a launcher (the first game's) broadcasts a 16-byte query (magic "AO2D", version, type, nonce, all
    // big-endian uint32) to UDP kDiscoveryPort; a running host answers with type 2 and the same nonce.
    void StartDiscoveryResponder()
    {
      SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_ANY);
      addr.sin_port = htons(kDiscoveryPort);
      int reuse = 1;
      if (s != INVALID_SOCKET)
      {
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
      }
      if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0)
      {
        Log("ERROR: cannot bind UDP %u for LAN discovery (error %d)", kDiscoveryPort, WSAGetLastError());
        if (s != INVALID_SOCKET)
        {
          closesocket(s);
        }
        return;
      }
      Log("LAN discovery responder on UDP %u", kDiscoveryPort);
      std::thread([s]() {
        constexpr uint32_t kMagic = 0x414F3244; // "AO2D"
        while (true)
        {
          uint32_t packet[4] = {};
          sockaddr_in from = {};
          socklen_t from_len = sizeof(from);
          int n = recvfrom(s, reinterpret_cast<char *>(packet), sizeof(packet), 0, reinterpret_cast<sockaddr *>(&from),
                           &from_len);
          if (n < 0)
          {
            int err = WSAGetLastError();
#ifdef _WIN32
            if (err == WSAECONNRESET || err == WSAEMSGSIZE)
#else
            if (err == ECONNREFUSED || err == EINTR)
#endif
            {
              continue; // ICMP port unreachable from an earlier reply / oversized datagram
            }
            Log("LAN discovery stopped (error %d)", err);
            break;
          }
          if (n != sizeof(packet) || ntohl(packet[0]) != kMagic || ntohl(packet[1]) != 1 || ntohl(packet[2]) != 1)
          {
            continue;
          }
          packet[2] = htonl(2);
          sendto(s, reinterpret_cast<const char *>(packet), sizeof(packet), 0, reinterpret_cast<sockaddr *>(&from),
                 from_len);
          Log("LAN discovery query from %s", IpString(from.sin_addr.s_addr).c_str());
        }
      }).detach();
    }

    // The open games for the players window's room list (coop_invite.cpp): one line each,
    // "name<TAB>chapter<TAB>players<TAB>max<TAB>difficulty<TAB>address" (chapter: B-U-Friendly, e.g. 01_02;
    // address: the host's OpenPortroid address, which a JOIN goes to without looking the name up).
    // Public, not full, not on its way out.
    std::string GamesReply()
    {
      auto &st = state();
      std::lock_guard lock(st.mutex);
      std::string out;
      for (const auto &[gid, g] : st.games)
      {
        uint64_t max = ToU64(Get(g.fields, "MAX-PLAYERS", "2"), 2);
        if (!g.host || g.host->closed() || g.host->name().empty() || g.xnaddr.empty() || uint64_t(g.Joined()) >= max ||
            PrivateGame(g.fields) || Get(g.fields, "B-U-Mode", "CAMPAIGN") != "CAMPAIGN")
        {
          continue;
        }
        out += g.host->name() + "\t" + Get(g.fields, "B-U-Friendly") + "\t" + std::to_string(g.Joined()) + "\t" +
               std::to_string(max) + "\t" + Get(g.fields, "B-U-Difficulty") + "\t" + IpString(g.host->peer_ip()) + "\n";
      }
      return out;
    }

    // The presence service's GAME packet (coop_invite.cpp) for the game the
    // player `name` hosts here; empty when it hosts none.
    std::string GameReply(const std::string &name)
    {
      HostedGame game;
      if (name.empty() || !FindHostedGame(name, &game))
      {
        return "";
      }
      char session[32], xuid[32];
      std::snprintf(session, sizeof(session), "%016llx", (unsigned long long)game.session_id);
      std::snprintf(xuid, sizeof(xuid), "%016llx", (unsigned long long)game.host_xuid);
      std::string hex;
      for (uint8_t b : game.xnaddr)
      {
        char h[3];
        std::snprintf(h, sizeof(h), "%02x", b);
        hex += h;
      }
      return "AO2I1 GAME\ngid=" + std::to_string(game.gid) + "\nsession=" + session + "\nxnaddr=" + hex +
             "\nxuid=" + xuid + "\nprivate=" + (game.is_private ? "1" : "0") +
             "\nplayers=" + std::to_string(game.players) + "\n";
    }


    // ---------------------------------------------------------------------
    // Tunnel: players on the internet reach the public server through nginx
    // (its router only forwards HTTP). The game listens on 127.0.0.1 at the
    // three ports (StartTunnel) and opens, for each connection, an HTTP
    // request to /ao2/<fesl|theater|messenger> with "Upgrade: ao2-tunnel";
    // nginx passes it with the player's address (X-Real-IP) to the server's
    // bridge (StartTunnelBridge), which answers 101 and from then on both
    // sides carry the plain FESL / Theater / Messenger bytes. GAMEQ (the game
    // a player hosts, for invites) is a plain GET /ao2/gameq?name=<name>.
    // ---------------------------------------------------------------------

    constexpr char kTunnelUpgrade[] = "ao2-tunnel";

    std::string UrlEncode(const std::string &text)
    {
      std::string out;
      for (unsigned char c : text)
      {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.')
        {
          out += char(c);
        }
        else
        {
          char b[4];
          std::snprintf(b, sizeof(b), "%%%02X", c);
          out += b;
        }
      }
      return out;
    }

    std::string UrlDecode(const std::string &text)
    {
      std::string out;
      for (size_t i = 0; i < text.size(); i++)
      {
        if (text[i] == '%' && i + 2 < text.size())
        {
          out += char(std::strtoul(text.substr(i + 1, 2).c_str(), nullptr, 16));
          i += 2;
        }
        else
        {
          out += text[i] == '+' ? ' ' : text[i];
        }
      }
      return out;
    }

    void SetTimeout(SOCKET s, int seconds)
    {
#ifdef _WIN32
      DWORD ms = DWORD(seconds) * 1000;
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&ms), sizeof(ms));
#else
      timeval tv = {seconds, 0};
      setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#endif
    }

    bool SendAll(SOCKET s, const std::string &data)
    {
      size_t sent = 0;
      while (sent < data.size())
      {
        int n = send(s, data.data() + sent, int(data.size() - sent), kSendFlags);
        if (n <= 0)
        {
          return false;
        }
        sent += size_t(n);
      }
      return true;
    }

    // Reads an HTTP head (up to the blank line); `rest` gets what came after it.
    bool ReadHead(SOCKET s, std::string *head, std::string *rest)
    {
      std::string buffer;
      char chunk[2048];
      while (buffer.size() < 16384)
      {
        size_t end = buffer.find("\r\n\r\n");
        if (end != std::string::npos)
        {
          *head = buffer.substr(0, end + 2);
          *rest = buffer.substr(end + 4);
          return true;
        }
        int n = recv(s, chunk, sizeof(chunk), 0);
        if (n <= 0)
        {
          return false;
        }
        buffer.append(chunk, size_t(n));
      }
      return false;
    }

    // A header's value from an HTTP head ("Name: value"), case-insensitive name.
    std::string Header(const std::string &head, const std::string &name)
    {
      size_t at = 0;
      while ((at = head.find("\r\n", at)) != std::string::npos)
      {
        at += 2;
        if (head.size() - at > name.size() && head[at + name.size()] == ':' &&
            std::equal(name.begin(), name.end(), head.begin() + at,
                       [](char a, char b) { return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b)); }))
        {
          size_t v = head.find_first_not_of(' ', at + name.size() + 1);
          return v == std::string::npos ? "" : head.substr(v, head.find("\r\n", v) - v);
        }
      }
      return "";
    }

    template <typename T>
    void RunTunneled(SOCKET c, uint32_t ip, uint32_t local, const std::string &key)
    {
      auto conn = std::make_shared<T>(c);
      conn->SetTunnel(ip, local, key);
      conn->Run();
    }

    void SendText(SOCKET c, const std::string &body)
    {
      SendAll(c, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) +
                     "\r\nConnection: close\r\n\r\n" + body);
    }

    // "name=<value>" from a path's query, decoded.
    std::string QueryName(const std::string &path)
    {
      size_t q = path.find("name=");
      return q == std::string::npos ? "" : UrlDecode(path.substr(q + 5, path.find('&', q) - q - 5));
    }

    void ServeTunnel(SOCKET c)
    {
      SetTimeout(c, 10);
      std::string head, rest;
      if (!ReadHead(c, &head, &rest))
      {
        closesocket(c);
        return;
      }
      // "GET /ao2/theater HTTP/1.1"
      size_t sp = head.find(' ');
      std::string path = sp == std::string::npos ? "" : head.substr(sp + 1, head.find(' ', sp + 1) - sp - 1);
      // nginx sets X-Real-IP; without it (a test without nginx) the player
      // is where the connection comes from.
      uint32_t ip = ParseIp(Header(head, "X-Real-IP"));
      if (!ip)
      {
        sockaddr_in a = {};
        socklen_t len = sizeof(a);
        if (getpeername(c, reinterpret_cast<sockaddr *>(&a), &len) == 0)
        {
          ip = a.sin_addr.s_addr;
        }
      }
      // Where that game's own tunnel listens (its net_bind_ip; 127.0.0.1).
      uint32_t local = ParseIp(Header(head, "X-AO2-Local"));
      if (!IsLoopback(local))
      {
        local = htonl(INADDR_LOOPBACK);
      }
      std::string key = Header(head, "X-AO2-Key");
      if (path.rfind("/ao2/gameq?name=", 0) == 0)
      {
        SendText(c, GameReply(UrlDecode(path.substr(16))));
        closesocket(c);
        return;
      }
      if (path == "/ao2/games")
      {
        SendText(c, GamesReply());
        closesocket(c);
        return;
      }
      std::string kind = path.rfind("/ao2/", 0) == 0 ? path.substr(5) : "";
      bool upgrade = Header(head, "Upgrade") == kTunnelUpgrade;
      if (!ip || !upgrade || !rest.empty() || (kind != "fesl" && kind != "theater" && kind != "messenger"))
      {
        Log("tunnel: bad request %s from %s", path.c_str(), Header(head, "X-Real-IP").c_str());
        SendAll(c, "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        closesocket(c);
        return;
      }
      SetTimeout(c, 0);
      if (!SendAll(c, std::string("HTTP/1.1 101 Switching Protocols\r\nUpgrade: ") + kTunnelUpgrade +
                          "\r\nConnection: Upgrade\r\n\r\n"))
      {
        closesocket(c);
        return;
      }
      int nodelay = 1;
      setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
      if (kind == "fesl")
      {
        RunTunneled<FeslConn>(c, ip, local, key);
      }
      else if (kind == "theater")
      {
        RunTunneled<TheaterConn>(c, ip, local, key);
      }
      else
      {
        RunTunneled<MessengerConn>(c, ip, local, key);
      }
    }

    std::atomic<bool> g_tunnel{false};
    std::string g_tunnel_host;     // the server's name (the Host header)
    std::atomic<uint32_t> g_tunnel_ip{0};
    uint16_t g_tunnel_port = 80;   // the server's HTTP port (nginx)
    uint32_t g_tunnel_local = 0;   // where this game's tunnel listens

    // An HTTP connection to the public server: the request sent, the answer's
    // head read. INVALID_SOCKET when it cannot be reached.
    SOCKET TunnelOpen(const std::string &request, std::string *head, std::string *rest)
    {
      SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      if (s == INVALID_SOCKET)
      {
        return s;
      }
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(g_tunnel_port);
      addr.sin_addr.s_addr = g_tunnel_ip;
      SetTimeout(s, 10);
      if (connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || !SendAll(s, request) ||
          !ReadHead(s, head, rest))
      {
        closesocket(s);
        return INVALID_SOCKET;
      }
      return s;
    }

    // Only the active login can publish results. The upstream pump owns
    // writes to the server so a query never splits a guest packet.
    using FriendClock = std::chrono::steady_clock;
    struct FriendChannel
    {
      std::mutex mutex;
      FriendList list;
      uint32_t serial = 0;
      std::string queued, query;
      bool lan = false;
      LanInvitation offer;
      uint64_t dismissed = 0;
      HostedGame join;
      std::string answer;
      FriendClock::time_point poll{}, answer_deadline{};
      FriendClock::time_point next{}, deadline{};
    };
    std::mutex active_mutex;
    std::weak_ptr<FriendChannel> active_channel;

    void PublishFriends(const FriendList &list)
    {
#ifdef _WIN32
      using Update = void (*)(const uint64_t *, const char *const *, uint32_t);
      static auto update = reinterpret_cast<Update>(
          GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), "rex_xam_set_mp_friends"));
      if (!update) return;
      std::vector<uint64_t> ids;
      std::vector<const char *> names;
      for (const auto &entry : list.entries)
      {
        if (entry.kind != "friend") continue;
        ids.push_back(entry.id);
        names.push_back(entry.name.c_str());
      }
      update(ids.data(), names.data(), uint32_t(ids.size()));
#endif
    }

    // Local reads and incoming network frames share the client socket.
    struct ProgressTunnel
    {
      std::mutex mutex;
      uint64_t uid = 0;
      std::mutex client_write;
      std::shared_ptr<FriendChannel> channel = std::make_shared<FriendChannel>();
      bool host = false, logged_in = false;

      ~ProgressTunnel()
      {
        std::lock_guard lock(active_mutex);
        if (active_channel.lock() == channel)
        {
          active_channel.reset();
          PublishFriends({});
        }
      }

      bool SendFriends(SOCKET server)
      {
        std::string frame;
        {
          std::lock_guard lock(channel->mutex);
          frame.swap(channel->queued);
          auto now = FriendClock::now();
          if (!channel->answer.empty())
          {
            frame += channel->answer;
            channel->answer.clear();
          }
          else if (channel->lan && !channel->offer.waiting && now >= channel->poll)
          {
            frame += Build("linv", 0xc0000001, {{"TXN", "Poll"}});
            channel->poll = now + std::chrono::seconds(1);
          }
        }
        return frame.empty() || SendAll(server, frame);
      }

      void ReceiveFriends(uint32_t serial, const Fields &fields)
      {
        FriendList result;
        result.status = Get(fields, "status", "unavailable");
        result.name = Get(fields, "name");
        result.inviter = Get(fields, "inviter");
        auto count = std::min<uint64_t>(132, ToU64(Get(fields, "count")));
        for (unsigned i = 0; i < count; ++i)
        {
          auto key = std::to_string(i) + ".";
          result.entries.push_back({ToU64(Get(fields, key + "id")), Get(fields, key + "name"),
                                    Get(fields, key + "kind")});
        }
        std::lock_guard guard(active_mutex);
        if (active_channel.lock() != channel) return;
        std::lock_guard lock(channel->mutex);
        if (serial != channel->serial) return;
        if (result.status != "unavailable") PublishFriends(result);
        channel->list = std::move(result);
        channel->next = FriendClock::now() + std::chrono::seconds(4);
      }

      std::string Filter(std::string frame, bool upstream, std::string &local_reply)
      {
        auto type = frame.substr(0, 4);
        if (type != "acct" && type != "rank" && type != "recp" && type != "mprg" && type != "frnd" && type != "linv") return frame;
        uint32_t flags;
        std::memcpy(&flags, frame.data() + 4, 4);
        flags = ntohl(flags);
        auto id = flags & 0xFFFFFF;
        auto fields = ParseBody(frame.data() + 12, frame.size() - 12);
        auto txn = Get(fields, "TXN");
        std::lock_guard lock(mutex);
        if (!upstream && type == "linv")
        {
          std::lock_guard guard(channel->mutex);
          auto &offer = channel->offer;
          auto token = ToU64(Get(fields, "id"));
          // An older poll can arrive after the player has dismissed its popup.
          if (id == 1 && (!token || token != channel->dismissed) && !offer.waiting && !offer.failed)
            offer = {token, Get(fields, "name")};
          if (id == 2 && offer.waiting)
          {
            HostedGame game;
            game.host_xuid = ToU64(Get(fields, "xuid"));
            game.session_id = ToU64(Get(fields, "session"));
            game.xnaddr = Base64Decode(Get(fields, "address"));
            if (token && token == offer.id && game.host_xuid && game.session_id && game.xnaddr.size() == 36)
            {
              channel->join = std::move(game);
              offer = {};
            }
            else
            {
              offer.waiting = false;
              offer.failed = true;
            }
          }
          return {};
        }
        if (!upstream && type == "frnd")
        {
          ReceiveFriends(id, fields);
          return {};
        }
        if (!upstream && type == "acct" && Get(fields, "friendService") == "1")
        {
          {
            std::lock_guard guard(active_mutex);
            std::lock_guard channel_lock(channel->mutex);
            channel->lan = !host && REXCVAR_GET(ao2_net_mode) == "lan" && Get(fields, "lanInvites") == "1";
            active_channel = channel;
            PublishFriends({});
          }
          Friends("");
        }
        if (upstream && type == "acct" && (txn == "NuXBL360Login" || txn == "XBL360Login"))
        {
          uid = ToU64(Get(fields, "xuid"), 1) & 0x7FFFFFFF;
          logged_in = true;
          if (host) return frame;
          local_owner = uid;
          fields.emplace_back("localProgress", "1");
          return Build(type, flags, fields);
        }
        if (!upstream && type == "mprg")
        {
          ReceiveGuestStats(fields, uid);
          return {};
        }
        if (host || (type != "rank" && type != "recp")) return frame;
        if (upstream)
        {
          // Keep the original request on the wire for other players and
          // leaderboards. Persist writes before waiting for a network reply.
          if (txn == "UpdateStats" && Get(fields, "u.0.s.0.k").starts_with("mp_"))
            Progress({type, flags, fields}, uid);
          else if (type == "recp" && Get(fields, "recordName") == "CurrentRanking" &&
                   Get(fields, "owner") == std::to_string(uid) && txn != "GetRecordAsMap")
            Progress({type, flags, fields}, uid);
          else if (((txn == "GetStats" || txn == "GetRankedStatsForOwners") &&
                    Get(fields, "keys.0").starts_with("mp_") &&
                    (txn != "GetRankedStatsForOwners" || Get(fields, "owners.[]") == "1")) ||
                   (txn == "GetRecordAsMap" && Get(fields, "recordName") == "CurrentRanking"))
          {
            auto owner = Get(fields, txn == "GetRankedStatsForOwners" ? "owners.0.ownerId" : "owner");
            if (uid && ToU64(owner, uid) == uid)
            {
              auto result = Progress({type, flags, fields}, uid);
              if (!result.empty())
              {
                local_reply = Build(type, 0x80000000 | id, result);
                return {};
              }
            }
          }
        }
        return frame;
      }
    };

    void Pump(SOCKET from, SOCKET to, ProgressTunnel *progress, bool upstream, std::string buffer = {})
    {
      char chunk[16384];
      while (true)
      {
        if (progress)
        {
          while (buffer.size() >= 12)
          {
            uint32_t length;
            std::memcpy(&length, buffer.data() + 8, 4);
            length = ntohl(length);
            if (length < 12 || length > (1u << 20)) goto done;
            if (buffer.size() < length) break;
            std::string reply;
            auto frame = progress->Filter(buffer.substr(0, length), upstream, reply);
            if (!reply.empty() || !upstream)
            {
              std::lock_guard lock(progress->client_write);
              if (!reply.empty() && !SendAll(from, reply)) goto done;
              if (!frame.empty() && !SendAll(to, frame)) goto done;
            }
            else if (!frame.empty() && !SendAll(to, frame)) goto done;
            buffer.erase(0, length);
          }
        }
        else if (!buffer.empty())
        {
          if (!SendAll(to, buffer)) break;
          buffer.clear();
        }
        if (progress && upstream && progress->logged_in)
        {
          if (!progress->SendFriends(to)) goto done;
          fd_set reads;
          FD_ZERO(&reads);
          FD_SET(from, &reads);
          timeval wait{0, 100000};
          int ready = select(int(from + 1), &reads, nullptr, nullptr, &wait);
          if (!ready) continue;
          if (ready < 0) goto done;
        }
        int n = recv(from, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        buffer.append(chunk, size_t(n));
      }
    done:
#ifdef _WIN32
      shutdown(from, SD_BOTH);
      shutdown(to, SD_BOTH);
#else
      shutdown(from, SHUT_RDWR);
      shutdown(to, SHUT_RDWR);
#endif
    }

    void ForwardToTunnel(SOCKET local, const std::string &kind)
    {
      std::string head, rest;
      std::string key = opnet::KeyHex();
      SOCKET remote = TunnelOpen("GET /ao2/" + kind + " HTTP/1.1\r\nHost: " + g_tunnel_host + "\r\nUpgrade: " +
                                     kTunnelUpgrade + "\r\nConnection: Upgrade\r\nX-AO2-Local: " +
                                     IpString(g_tunnel_local) + "\r\n" +
                                     (key.empty() ? "" : "X-AO2-Key: " + key + "\r\n") + "\r\n",
                                 &head, &rest);
      if (remote == INVALID_SOCKET || head.find(" 101 ") == std::string::npos)
      {
        Log("tunnel %s: %s answered %s", kind.c_str(), g_tunnel_host.c_str(),
            remote == INVALID_SOCKET ? "nothing" : head.substr(0, head.find("\r\n")).c_str());
        if (remote != INVALID_SOCKET)
        {
          closesocket(remote);
        }
        closesocket(local);
        return;
      }
      SetTimeout(remote, 0);
      int nodelay = 1;
      setsockopt(remote, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
      Log("tunnel %s open", kind.c_str());
      ProgressTunnel progress;
      auto *filter = kind == "fesl" ? &progress : nullptr;
      std::thread up([local, remote, filter]() { Pump(local, remote, filter, true); });
      Pump(remote, local, filter, false, std::move(rest));
      up.join();
      closesocket(remote);
      closesocket(local);
      Log("tunnel %s closed", kind.c_str());
    }

    // 127.0.0.1:port -> the tunnel. False when the port is taken (another
    // game on this PC already forwards it, or runs a server).
    bool ListenTunnel(uint16_t port, const std::string &kind)
    {
      SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(port);
      addr.sin_addr.s_addr = g_tunnel_local;
      if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
          listen(s, 16) != 0)
      {
        if (s != INVALID_SOCKET)
        {
          closesocket(s);
        }
        return false;
      }
      std::thread([s, kind]() {
        while (true)
        {
          SOCKET c = accept(s, nullptr, nullptr);
          if (c == INVALID_SOCKET)
          {
            break;
          }
          int nodelay = 1;
          setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
          std::thread([c, kind]() { ForwardToTunnel(c, kind); }).detach();
        }
      }).detach();
      return true;
    }
  } // namespace

  LanInvitation CurrentLanInvitation()
  {
    std::lock_guard guard(active_mutex);
    auto channel = active_channel.lock();
    if (!channel) return {};
    std::lock_guard lock(channel->mutex);
    auto &offer = channel->offer;
    if (offer.waiting && FriendClock::now() >= channel->answer_deadline)
    {
      offer.waiting = false;
      offer.failed = true;
    }
    return offer;
  }

  void AnswerLanInvitation(uint64_t id, bool accept)
  {
    std::lock_guard guard(active_mutex);
    auto channel = active_channel.lock();
    if (!channel) return;
    std::lock_guard lock(channel->mutex);
    auto &offer = channel->offer;
    if (!id || id != offer.id || offer.waiting) return;
    channel->answer = Build("linv", accept ? 0xc0000002 : 0xc0000003,
                            {{"TXN", accept ? "Accept" : "Decline"}, {"id", std::to_string(id)}});
    if (accept)
    {
      offer.waiting = true;
      channel->answer_deadline = FriendClock::now() + std::chrono::seconds(6);
    }
    else
    {
      channel->dismissed = id;
      offer = {};
    }
  }

  bool TakeLanJoin(HostedGame &game)
  {
    std::lock_guard guard(active_mutex);
    auto channel = active_channel.lock();
    if (!channel) return false;
    std::lock_guard lock(channel->mutex);
    if (!channel->join.host_xuid) return false;
    game = std::exchange(channel->join, {});
    return true;
  }

  FriendList Friends(const std::string &query, const char *action, uint64_t target)
  {
    std::lock_guard guard(active_mutex);
    auto channel = active_channel.lock();
    if (!channel) return {"offline", {}, {}};
    std::lock_guard lock(channel->mutex);
    auto now = FriendClock::now();
    auto &list = channel->list;
    if (list.busy && now >= channel->deadline)
    {
      list.status = "timeout";
      list.busy = false;
      channel->next = now + std::chrono::seconds(4);
    }
    if (!list.busy && (action || channel->query != query || now >= channel->next))
    {
      if (channel->query != query)
        std::erase_if(list.entries, [](const auto &row) { return row.kind == "match"; });
      channel->query = query;
      channel->serial = channel->serial % 0xffffff + 1;
      channel->queued = Build("frnd", 0xc0000000 | channel->serial, {{"TXN", action ? action : "List"},
                              {"query", Clean(query)}, {"target", std::to_string(target)}});
      list.busy = true;
      channel->deadline = now + std::chrono::seconds(8);
    }
    return list;
  }

  void GuestMatch(uint32_t controller, uint32_t pri)
  {
    auto owner = local_owner.load();
    if (!owner || !controller || !pri) return;
    std::lock_guard lock(state().mutex);
    if (guest_session.owner == owner && guest_session.controller == controller && guest_session.pri == pri) return;
    guest_session = {owner, controller, pri, {}};
    Log("MP local guest profile %llu, PRI %08X", (unsigned long long)owner, pri);
  }

  void GuestCounter(uint64_t owner, const char *key, double value, bool add, bool record, bool replicated)
  {
    if (!std::isfinite(value) || !key) return;
    bool rank = std::string_view(key) == "CurrentRanking";
    if (!rank && !std::string_view(key).starts_with("mp_")) return;
    auto uid = local_owner.load();
    if (!uid || (!replicated && (owner & 0x7FFFFFFF) != uid)) return;
    auto &st = state();
    std::lock_guard lock(st.mutex);
    if (guest_session.owner != uid || !guest_session.pri) return;
    LoadData(st);
    if (!st.data_loaded) return;
    auto &stats = st.stats[uid];
    auto [it, fresh] = guest_session.counters.try_emplace(key);
    auto &counter = it->second;
    if (counter.reported || (replicated && counter.native)) return;
    if (fresh && stats.count(key)) counter.base = std::strtod(stats.at(key).c_str(), nullptr);
    if (!replicated && !counter.native)
    {
      counter.native = true;
      counter.current = 0;
    }
    if (record) counter.current = std::max(counter.current, value);
    else if (add) counter.current += value;
    else counter.current = value;
    double total = record ? std::max(counter.base, counter.current) : counter.base + counter.current;
    auto text = rank ? std::to_string(int(total)) : StatNumber(total);
    if (stats[key] == text) return;
    stats[key] = std::move(text);
    st.data_dirty = true;
    // Do not block the render or gameplay thread on a disk write per shot.
    if (!st.retry_pending)
    {
      st.retry_pending = true;
      std::thread([pending = ServerState()] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::lock_guard lock(pending->mutex);
        pending->retry_pending = false;
        SaveOrRetry();
      }).detach();
    }
  }

  void FlushGuestProgress()
  {
    if (!local_owner) return;
    std::lock_guard lock(state().mutex);
    SaveOrRetry();
    guest_session = {};
  }

  // LAN normally connects straight to the host. Keep login and lobby traffic
  // intact while resolving this player's progress through the same filter as
  // OpenPortroid. Use a private, ephemeral listener, even for two PCs simulated
  // on different loopback addresses on one machine.
  uint16_t GuestLobbyPort(uint32_t server, uint32_t &local)
  {
    if (REXCVAR_GET(ao2_net_mode) != "lan") return 0;
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    auto bind_ip = ParseIp(rex::cvar::GetFlagByName("net_bind_ip"));
    address.sin_addr.s_addr = bind_ip ? bind_ip : htonl(INADDR_LOOPBACK);
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) return 0;
    socklen_t len = sizeof(address);
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), len) ||
        getsockname(listener, reinterpret_cast<sockaddr *>(&address), &len) || listen(listener, 1))
    {
      closesocket(listener);
      return 0;
    }
    local = ntohl(address.sin_addr.s_addr);
    std::thread([listener, address, server, bind_ip]() {
      fd_set set;
      FD_ZERO(&set);
      FD_SET(listener, &set);
      timeval timeout{10, 0};
      sockaddr_in peer = {};
      socklen_t n = sizeof(peer);
      SOCKET client = select(int(listener + 1), &set, nullptr, nullptr, &timeout) > 0
                          ? accept(listener, reinterpret_cast<sockaddr *>(&peer), &n) : INVALID_SOCKET;
      closesocket(listener);
      if (client == INVALID_SOCKET) return;
      if (peer.sin_addr.s_addr != address.sin_addr.s_addr)
      {
        closesocket(client);
        return;
      }
      SOCKET remote = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      sockaddr_in src = {}, dst = {};
      src.sin_family = dst.sin_family = AF_INET;
      src.sin_addr.s_addr = bind_ip;
      dst.sin_addr.s_addr = htonl(server);
      dst.sin_port = htons(kFeslPort);
      if (remote != INVALID_SOCKET && (!bind_ip || !bind(remote, reinterpret_cast<sockaddr *>(&src), sizeof(src))) &&
          !connect(remote, reinterpret_cast<sockaddr *>(&dst), sizeof(dst)))
      {
        ProgressTunnel progress;
        progress.host = REXCVAR_GET(ao2_coop_server);
        std::thread up([&] { Pump(client, remote, &progress, true); });
        Pump(remote, client, &progress, false);
        up.join();
      }
      if (remote != INVALID_SOCKET) closesocket(remote);
      closesocket(client);
    }).detach();
    return ntohs(address.sin_port);
  }

  uint32_t ResolveIp(const std::string &address)
  {
    if (uint32_t ip = ParseIp(address))
    {
      return ip;
    }
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (address.empty() || getaddrinfo(address.c_str(), nullptr, &hints, &res) != 0 || !res)
    {
      return 0;
    }
    uint32_t ip = reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(res);
    return ip;
  }

  bool SetPublicAddress(const std::string &address)
  {
    uint32_t ip = ResolveIp(address);
    g_public_ip = ip;
    if (ip)
    {
      Log("public address: %s (%s), given to players outside the LAN", IpString(ip).c_str(), address.c_str());
    }
    return ip != 0;
  }

  std::vector<LocalAddress> LocalAddresses()
  {
    std::vector<LocalAddress> out;
#ifdef _WIN32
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
      char name[256] = {};
      WideCharToMultiByte(CP_UTF8, 0, a->Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
      for (auto *u = a->FirstUnicastAddress; u; u = u->Next)
      {
        auto *in = reinterpret_cast<sockaddr_in *>(u->Address.lpSockaddr);
        uint32_t ip = in->sin_addr.s_addr;
        bool radmin = std::strstr(name, "Radmin") != nullptr || (ntohl(ip) >> 24) == 26;
        out.push_back({IpString(ip), name, radmin});
      }
    }
    #else
    ifaddrs *list = nullptr;
    if (getifaddrs(&list) != 0)
    {
      return out;
    }
    for (auto *a = list; a; a = a->ifa_next)
    {
      if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || !(a->ifa_flags & IFF_UP) || a->ifa_flags & IFF_LOOPBACK)
      {
        continue;
      }
      uint32_t ip = reinterpret_cast<sockaddr_in *>(a->ifa_addr)->sin_addr.s_addr;
      out.push_back({IpString(ip), a->ifa_name, (ntohl(ip) >> 24) == 26});
    }
    freeifaddrs(list);
#endif
    return out;
  }

  bool StartServer(bool log_to_console, bool loopback_only)
  {
    g_log_console = log_to_console;
#ifdef _WIN32
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    for (const auto &a : LocalAddresses())
    {
      Log("this computer: %s (%s)%s", a.ip.c_str(), a.adapter.c_str(), a.radmin ? "  <- Radmin VPN" : "");
    }
    // FESL advertises the presence port in Hello. Publish it before
    // accepting clients. Steam and tunnel relays require fixed ports.
    // A failed startup must leave no orphan listeners in the game process.
    SOCKET theater = OpenListener(kTheaterPort);
    if (theater == INVALID_SOCKET)
      return false;
    SOCKET fesl = OpenListener(kFeslPort);
    if (fesl == INVALID_SOCKET)
    {
      closesocket(theater);
      return false;
    }
    uint16_t port = kMessengerPort;
    SOCKET messenger = OpenListener(port);
    if (messenger == INVALID_SOCKET && !log_to_console && REXCVAR_GET(ao2_net_mode) == "lan")
      messenger = OpenListener(0, &port);
    if (messenger == INVALID_SOCKET)
    {
      closesocket(fesl);
      closesocket(theater);
      return false;
    }
    advertised_messenger_port = port;
    AcceptClients<TheaterConn>(theater, loopback_only);
    AcceptClients<MessengerConn>(messenger, loopback_only);
    AcceptClients<FeslConn>(fesl, loopback_only);
    if (!loopback_only) StartDiscoveryResponder();
    return true;
  }

  void LogMessage(const std::string &text) { Log("%s", text.c_str()); }

  void SetMpInviter(uint64_t xuid, const std::string &name)
  {
    std::lock_guard lock(state().mutex);
    state().inviter_xuid = xuid;
    state().inviter_name = name;
  }

  void SelectMpServer(uint32_t ip)
  {
    SetMpInviter(0, {});
    mp_server = steam::IsVirtual(ip) ? ip : 0;
    Log("Steam MP server: %s", IpString(mp_server.load()).c_str());
  }

  uint32_t MpServer() { return mp_server.load(); }

  void SetMpGuests(std::vector<uint32_t> guests)
  {
    std::lock_guard lock(state().mutex);
    mp_guests = std::move(guests);
  }

  std::vector<LanGuest> LanGuests(uint32_t gid)
  {
    std::vector<LanGuest> result;
    auto &st = state();
    std::lock_guard lock(st.mutex);
    auto it = st.games.find(gid);
    if (it == st.games.end()) return result;
    const auto &game = it->second;
    for (auto &[uid, ref] : st.theater_clients)
    {
      auto client = ref.lock();
      if (!client || client->closed() || client == game.host || client->uid() != uid ||
          std::any_of(game.players.begin(), game.players.end(), [uid](const Player &p) { return p.uid == uid; }))
        continue;
      auto offer = game.offers.find(uid);
      result.push_back({uid, client->name(), offer != game.offers.end() && offer->second.guest.lock() == client &&
                                             offer->second.expires > std::chrono::steady_clock::now()});
    }
    return result;
  }

  bool InviteLanGuest(uint32_t gid, uint64_t uid)
  {
    auto &st = state();
    std::lock_guard lock(st.mutex);
    auto it = st.games.find(gid);
    auto guest = st.theater_clients.find(uid);
    if (it == st.games.end() || guest == st.theater_clients.end()) return false;
    auto client = guest->second.lock();
    auto &game = it->second;
    if (!client || client->closed() || client == game.host || client->uid() != uid ||
        uint64_t(game.Joined()) >= ToU64(Get(game.fields, "MAX-PLAYERS"), 2)) return false;
    game.offers[uid] = {st.next_offer++, client, std::chrono::steady_clock::now() + std::chrono::seconds(60)};
    Log("LAN invitation: game %u to %s", gid, client->name().c_str());
    return true;
  }

  MpRoom LocalMpRoom()
  {
    std::lock_guard lock(state().mutex);
    for (auto &[gid, g] : state().games)
    {
      if (!g.host || !IsLoopback(g.host->peer_ip()) || g.host->closed()) continue;
      MpRoom room;
      room.gid = gid;
      room.name = g.host->name();
      // Only public browser attributes. Tickets, session keys and player
      // addresses stay on the private Theater connection.
      room.browser_data = "GID=" + std::to_string(gid) + "\nHU=" + std::to_string(g.host->uid()) + "\n";
      for (const auto &[key, value] : g.fields)
      {
        if ((key == "B-version" || key.starts_with("B-U-")) && key.size() <= 64 && value.size() <= 256 &&
            key.find_first_of("=\r\n") == std::string::npos && value.find_first_of("\r\n") == std::string::npos &&
            room.browser_data.size() + key.size() + value.size() < 3800)
          room.browser_data += key + "=" + value + "\n";
      }
      room.mode = Get(g.fields, "B-U-Mode", "VERSUS");
      room.map = Get(g.fields, "B-U-Map");
      room.players = g.Joined();
      room.capacity = int(std::clamp<uint64_t>(ToU64(Get(g.fields, "MAX-PLAYERS"), 2), 2, 12));
      room.friends_only = PrivateGame(g.fields);
      return room;
    }
    return {};
  }

  bool FindHostedGame(const std::string &host_name, HostedGame *out)
  {
    auto &st = state();
    std::lock_guard lock(st.mutex);
    for (const auto &[gid, g] : st.games)
    {
      if (!g.host || g.host->closed() || PlayerName(g.host->name()) != PlayerName(host_name) || g.xnaddr.empty())
      {
        continue;
      }
      out->gid = gid;
      // XB360SESS: the session id as a signed decimal (online sessions have the top bit set).
      out->session_id = uint64_t(std::strtoll(Get(g.fields, "XB360SESS", "0").c_str(), nullptr, 10));
      out->xnaddr = Base64Decode(g.xnaddr);
      auto x = st.xuids.find(g.host->uid());
      out->host_xuid = x != st.xuids.end() ? ToU64(x->second) : 0;
      out->is_private = PrivateGame(g.fields);
      out->chapter = Get(g.fields, "B-U-Friendly");
      out->players = g.Joined();
      out->max_players = int(ToU64(Get(g.fields, "MAX-PLAYERS", "2"), 2));
      out->map = Get(g.fields, "B-U-Map");
      return out->session_id != 0 && out->xnaddr.size() == 36;
    }
    return false;
  }


  bool StartTunnelBridge(uint16_t port)
  {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // nginx only
#ifndef _WIN32
    int reuse = 1;
    if (s != INVALID_SOCKET)
    {
      setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
    }
#endif
    if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
        listen(s, 64) != 0)
    {
      Log("ERROR: cannot listen on 127.0.0.1:%u for the tunnel (error %d)", port, WSAGetLastError());
      if (s != INVALID_SOCKET)
      {
        closesocket(s);
      }
      return false;
    }
    Log("tunnel bridge on 127.0.0.1:%u (nginx: /ao2/)", port);
    std::thread([s]() {
      while (true)
      {
        SOCKET c = accept(s, nullptr, nullptr);
        if (c == INVALID_SOCKET)
        {
          break;
        }
        std::thread([c]() { ServeTunnel(c); }).detach();
      }
    }).detach();
    return true;
  }

  bool TunnelActive()
  {
    return g_tunnel;
  }

  bool TunnelGameQuery(const std::string &name, std::string *packet)
  {
    if (!g_tunnel)
    {
      return false;
    }
    std::string head, rest;
    SOCKET s = TunnelOpen("GET /ao2/gameq?name=" + UrlEncode(name) + " HTTP/1.1\r\nHost: " + g_tunnel_host +
                              "\r\nConnection: close\r\n\r\n",
                          &head, &rest);
    if (s == INVALID_SOCKET)
    {
      return false;
    }
    char chunk[2048];
    int n;
    while ((n = recv(s, chunk, sizeof(chunk), 0)) > 0)
    {
      rest.append(chunk, size_t(n));
    }
    closesocket(s);
    *packet = rest;
    return head.find(" 200 ") != std::string::npos && !rest.empty();
  }

  bool TunnelListGames(std::vector<OpenGame> *out)
  {
    out->clear();
    if (!g_tunnel)
    {
      return false;
    }
    std::string head, rest;
    SOCKET s = TunnelOpen("GET /ao2/games HTTP/1.1\r\nHost: " + g_tunnel_host + "\r\nConnection: close\r\n\r\n", &head,
                          &rest);
    if (s == INVALID_SOCKET)
    {
      return false;
    }
    char chunk[2048];
    int n;
    while ((n = recv(s, chunk, sizeof(chunk), 0)) > 0)
    {
      rest.append(chunk, size_t(n));
    }
    closesocket(s);
    if (head.find(" 200 ") == std::string::npos)
    {
      return false;
    }
    size_t at = 0;
    while (at < rest.size())
    {
      size_t end = rest.find('\n', at);
      std::string line = rest.substr(at, end == std::string::npos ? std::string::npos : end - at);
      at = end == std::string::npos ? rest.size() : end + 1;
      std::vector<std::string> parts;
      size_t p = 0;
      while (true)
      {
        size_t tab = line.find('\t', p);
        parts.push_back(line.substr(p, tab == std::string::npos ? std::string::npos : tab - p));
        if (tab == std::string::npos)
        {
          break;
        }
        p = tab + 1;
      }
      if (parts.size() < 4 || parts[0].empty())
      {
        continue;
      }
      OpenGame g;
      g.host = parts[0];
      g.chapter = parts[1];
      g.players = std::atoi(parts[2].c_str());
      g.max_players = std::atoi(parts[3].c_str());
      g.difficulty = parts.size() > 4 ? parts[4] : "";
      g.vip = parts.size() > 5 ? ResolveIp(parts[5]) : 0;
      out->push_back(g);
    }
    return true;
  }

  std::string TunnelFindPlayer(const std::string &name, uint32_t *vip)
  {
    *vip = 0;
    if (!g_tunnel)
    {
      return "error";
    }
    std::string head, rest;
    SOCKET s = TunnelOpen("GET /ao2/find?name=" + UrlEncode(name) + " HTTP/1.1\r\nHost: " + g_tunnel_host +
                              "\r\nConnection: close\r\n\r\n",
                          &head, &rest);
    if (s == INVALID_SOCKET)
    {
      return "error";
    }
    char chunk[512];
    int n;
    while ((n = recv(s, chunk, sizeof(chunk), 0)) > 0)
    {
      rest.append(chunk, size_t(n));
    }
    closesocket(s);
    if (head.find(" 200 ") == std::string::npos)
    {
      return "error";
    }
    if (rest.rfind("online ", 0) == 0)
    {
      *vip = ParseIp(rest.substr(7));
      return *vip ? "online" : "error";
    }
    return rest == "offline" || rest == "unknown" ? rest : "error";
  }

  namespace
  {
    // The OpenPortroid server: the lobby through the tunnel (127.0.0.1 here),
    // the game traffic over its UDP port (openportroid_net.cpp).
    void StartOpenPortroid()
    {
      // "host" or "host:port" (the HTTP port, 80 by default; a test
      // without nginx gives the server's --tunnel-port).
      std::string server = REXCVAR_GET(ao2_openportroid_server);
      if (size_t colon = server.find(':'); colon != std::string::npos)
      {
        g_tunnel_port = uint16_t(std::atoi(server.c_str() + colon + 1));
        server.resize(colon);
      }
      uint32_t ip = ResolveIp(server);
      // A transient DNS failure at startup otherwise disables online play
      // for the whole session. Keep retries bounded on the startup thread.
      for (int delay = 250; !ip && !server.empty() && delay <= 1000; delay *= 2)
      {
        Log("OpenPortroid DNS lookup failed for %s, retrying in %d ms", server.c_str(), delay);
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
        ip = ResolveIp(server);
      }
      if (!ip)
      {
        Log("OpenPortroid server %s does not resolve: no online play", server.c_str());
        return;
      }
      opnet::Start(IpString(ip), uint16_t(REXCVAR_GET(ao2_openportroid_port)), REXCVAR_GET(ao2_openportroid_key));
      // The tunnel tells the server this game's key: wait a moment for the
      // sign-in, so the lobby shows this player at its virtual address.
      uint32_t vip = opnet::SelfIp(1500);
      g_tunnel_host = server;
      g_tunnel_ip = ip;
      // Two games on one PC (tests) each have a loopback address of their own.
      uint32_t bind_ip = ParseIp(rex::cvar::GetFlagByName("net_bind_ip"));
      g_tunnel_local = IsLoopback(bind_ip) ? bind_ip : htonl(INADDR_LOOPBACK);
      int bound = 0;
      bound += ListenTunnel(kFeslPort, "fesl");
      bound += ListenTunnel(kTheaterPort, "theater");
      bound += ListenTunnel(kMessengerPort, "messenger");
      g_tunnel = true;
      rex::cvar::SetFlagByName("net_title_server_ip", IpString(g_tunnel_local));
      Log("OpenPortroid server %s (%s): lobby through the tunnel (%d of 3 ports here%s), this player %s", server.c_str(),
          IpString(ip).c_str(), bound, bound < 3 ? ", the rest another game's on this PC" : "",
          vip ? IpString(vip).c_str() : "not signed in yet (game traffic straight, no NAT punching)");
    }
  } // namespace

  void Start()
  {
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa); // host names are looked up before the server starts
    std::string mode = REXCVAR_GET(ao2_net_mode);
    if (mode == "openportroid")
    {
      StartOpenPortroid();
      return;
    }
    if (mode == "steam")
    {
      // The LAN's roles (ao2_coop_server / ao2_coop_host, the launcher picks them), and Steam on top
      // (steam_net.cpp, started after the presence service): Steam players are other PCs at their virtual
      // addresses, a hosted game gets a Steam lobby.
      Log("ao2_net_mode = steam: LAN roles, Steam players at 127.64.0.0/10");
    }
    std::string host = REXCVAR_GET(ao2_coop_host);
    bool server = REXCVAR_GET(ao2_coop_server);
    if (!host.empty() && !server)
    {
      // The game asks XOnlineGetServiceInfo for EA's servers: the host's
      // (a host name is looked up once here).
      uint32_t ip = ResolveIp(host);
      if (ip)
      {
        rex::cvar::SetFlagByName("net_title_server_ip", IpString(ip));
      }
      Log("lobby server %s: %s", host.c_str(), ip ? IpString(ip).c_str() : "does not resolve");
    }
    if (!server)
    {
      return;
    }
    if (host.empty() && rex::cvar::GetFlagByName("net_title_server_ip").empty())
    {
      // The host's own game uses its server; a socket bound to a VPN address
      // (net_bind_ip) reaches it there, otherwise over loopback.
      std::string bind = rex::cvar::GetFlagByName("net_bind_ip");
      rex::cvar::SetFlagByName("net_title_server_ip", bind.empty() ? "127.0.0.1" : bind);
    }
    Log("Army of Two: The 40th Day co-op server (game connects to %s)", rex::cvar::GetFlagByName("net_title_server_ip").c_str());
    StartServer(false);
  }
} // namespace ao2::ea
