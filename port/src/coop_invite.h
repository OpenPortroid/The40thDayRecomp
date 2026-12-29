// coop_invite.h - Invites to a co-op game without Xbox Live (see coop_invite.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ao2::invite
{
  // Starts the presence service (UDP ao2_invite_port): finds the other
  // players and carries invites. Call once at startup, after ao2::ea::Start.
  void Start();

  // Require a fresh menu press after dismissing the Steam overlay.
  void NoteGuideInput(bool blocked, uint16_t buttons);

  // The port's players window for non-Steam connections.
  void ShowPlayers();
  // Any thread: the players key - closes the window when it is open, opens it
  // otherwise.
  void TogglePlayers();

  // Any thread: invites every player found to the game this player hosts
  // (scripted tests; the players window invites one by one).
  void InviteAll();

  // Any thread: the players window on its Open rooms page; JOIN to the first open room it lists (the
  // OpenPortroid server's, else the LAN's) - scripted tests, as the window's JOIN button.
  void ShowRooms();
  void JoinFirstRoom();

  // Any thread: invites the player at `ip` (network order; its presence
  // port) to the game this machine hosts, as the players window's Invite.
  // steam_net.cpp: a player who entered this game's Steam lobby.
  void InviteAddress(uint32_t ip, const std::string &name);

  // Any thread: tells the other players this one skipped a movie on the
  // lockstep frame `frame` (cutscene_skip.cpp; the partner skips it too).
  void SendSkip(uint32_t frame);

  // Any thread: tells the other players to move character `move` next to
  // `to` on lockstep frame `frame` (coop_teleport.cpp; this one does too).
  void SendTeleport(uint32_t frame, const std::string &to, const std::string &move);

  // Any thread: a packet of the desync correction (coop_resync.cpp) to the
  // players in a game.
  void SendResync(const std::string &type, uint32_t frame, const std::string &a, const std::string &b);

  // Simulation settings both machines of a network game must share
  // (decouple.cpp): ao2_decouple and ao2_sim_hz.
  struct SimSettings
  {
    bool decouple = false;
    int32_t sim_hz = 60;
    bool adaptive_step = false;
    bool operator==(const SimSettings &) const = default;
  };
  // Game thread, every frame: this machine's own settings and the ones in
  // effect, for the other players' presence (sent every second while in a
  // network game).
  void SetSimSettings(const SimSettings &own, const SimSettings &effective);
  // This machine hosts the lobby game.
  bool HostingGame();
  // The own settings of the player hosting the game this one joined (the one
  // at the lobby server's address first), if heard from in the last seconds.
  bool HostSimSettings(SimSettings *out);
  // A player in this network game who does not host it has `s` in effect.
  bool PartnerHasInEffect(const SimSettings &s);

  // Round trip to the active partner, in milliseconds. -1 while unavailable.
  int PartnerPingMs();

  // Any thread: there is an invite to answer / accept the newest one.
  bool HasPendingInvite();
  void AcceptPendingInvite();

  // Another player's custom masks (mask_locker.cpp), asked of that player's
  // game (found by name among the players heard from). Nothing is stored
  // anywhere else: over OpenPortroid the relay only passes the packets on.
  struct MaskInfo
  {
    std::string name;
    bool thumb = false;
    int slot = 0;
    size_t size = 0;
  };
  // Blocks up to ~3 s. False when the player is not found or does not answer.
  bool FetchMaskList(const std::string &player, std::vector<MaskInfo> *out);
  // Blocks up to ~20 s. `size` is what FetchMaskList listed.
  bool FetchMaskFile(const std::string &player, const std::string &name, bool thumb, size_t size,
                     std::vector<char> *out);
} // namespace ao2::invite
