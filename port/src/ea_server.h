// ea_server.h - Built-in EA online server for Army of Two: The 40th Day co-op.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ao2::ea
{
  // Applies the co-op cvars (where the game finds the EA server) and, with
  // --ao2_coop_server=true, starts the built-in FESL / Theater / Messenger
  // server in this process. Call once at startup, before the game goes online.
  void Start();
  uint16_t GuestLobbyPort(uint32_t server, uint32_t &local);
  struct FriendEntry {
    uint64_t id;
    std::string name, kind;
  };
  struct FriendList {
    std::string status, name;
    std::vector<FriendEntry> entries;
    bool busy = false;
    std::string inviter;
  };
  FriendList Friends(const std::string &query, const char *action = nullptr, uint64_t target = 0);
  void GuestMatch(uint32_t controller, uint32_t pri);
  void GuestCounter(uint64_t owner, const char *key, double value, bool add, bool record, bool replicated = false);
  void FlushGuestProgress();

  // MP signs in before the menu opens. Keep that login and switch the
  // Theater connection when the player selects a Steam room.
  struct MpRoom
  {
    std::string name, map, mode, browser_data;
    int players = 0, capacity = 0;
    bool friends_only = false;
    uint32_t gid = 0;
  };
  MpRoom LocalMpRoom();
  struct LanGuest
  {
    uint64_t uid;
    std::string name;
    bool invited;
  };
  std::vector<LanGuest> LanGuests(uint32_t gid);
  bool InviteLanGuest(uint32_t gid, uint64_t uid);
  struct LanInvitation
  {
    uint64_t id = 0;
    std::string host;
    bool waiting = false, failed = false;
  };
  LanInvitation CurrentLanInvitation();
  void AnswerLanInvitation(uint64_t id, bool accept);
  void SetMpInviter(uint64_t xuid, const std::string &name);
  void SelectMpServer(uint32_t ip);
  uint32_t MpServer();
  void SetMpGuests(std::vector<uint32_t> guests);

  // The server alone (the standalone server is in ArmyOfTwoOpenPortroid, ao2/lobby/):
  // listens on TCP 18131, 18485 and 13505 on all interfaces. Embedded LAN can
  // advertise an alternate Messenger port. Failure releases all TCP listeners.
  bool StartServer(bool log_to_console, bool loopback_only = false);

  // The server's address on the internet ("1.2.3.4" or a host name), for a
  // server behind NAT: players outside the LAN are sent it instead of the
  // address their connection arrived at. False when it does not resolve.
  bool SetPublicAddress(const std::string &address);

  // An IPv4 address, or a host name looked up; 0 when it does not resolve.
  uint32_t ResolveIp(const std::string &address);

  // The public server's end of the lobby tunnel (ea_server.cpp, "Tunnel"):
  // nginx passes /ao2/ here, on 127.0.0.1:port. False when it is taken.
  bool StartTunnelBridge(uint16_t port);

  // The game's end (ao2_net_mode = openportroid): whether the lobby goes
  // through the tunnel, and the server's GAME answer (coop_invite.cpp's
  // presence packet) for the game the player `name` hosts there.
  bool TunnelActive();
  bool TunnelGameQuery(const std::string &name, std::string *packet);
  // Finds a player by the name claimed on the server: "online" (its virtual
  // address in *vip), "offline", "unknown" (no such name) or "error".
  std::string TunnelFindPlayer(const std::string &name, uint32_t *vip);
  // The open games on the OpenPortroid server (its /ao2/games): public, not full. False when it did not answer.
  struct OpenGame
  {
    std::string host;    // the host's name
    std::string chapter; // "01_02"
    int players = 1;
    int max_players = 2;
    std::string difficulty;
    uint32_t vip = 0; // the host's OpenPortroid address (0: look the name up)
  };
  bool TunnelListGames(std::vector<OpenGame> *out);
  void LogMessage(const std::string &text);

  // IPv4 addresses of this computer's active adapters (to tell the partner).
  struct LocalAddress
  {
    std::string ip;
    std::string adapter;
    bool radmin = false; // Radmin VPN adapter / 26.x.x.x
  };
  std::vector<LocalAddress> LocalAddresses();

  // The lobby game hosted by the player `host_name` on this process's server
  // (invites, coop_invite.cpp): its Xbox Live session id (CGAM XB360SESS),
  // the host's XNADDR (its own EGAM R-XNADDR, 36 bytes) and XUID. Empty when
  // this process runs no server or that player hosts nothing.
  struct HostedGame
  {
    uint32_t gid = 0;
    uint64_t session_id = 0;
    std::vector<uint8_t> xnaddr;
    uint64_t host_xuid = 0;
    bool is_private = false;
    int players = 0;
    int max_players = 2; // MAX-PLAYERS
    std::string map;     // B-U-Map (the Steam lobby's mission; empty when the game gives none)
    std::string chapter; // B-U-Friendly: the checkpoint the game starts at ("01_02")
  };
  bool TakeLanJoin(HostedGame &game);
  bool FindHostedGame(const std::string &host_name, HostedGame *out);
} // namespace ao2::ea
