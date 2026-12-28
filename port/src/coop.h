// coop.h - Online co-op state shared by the port's hooks.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/ppc.h>

namespace ao2::coop
{
  // The 40th Day runs online co-op in deterministic lockstep, as the first
  // game does: both machines simulate the same frames from the exchanged pad
  // input, and every frame carries checksums that are compared with the
  // partner's (sub_82C9AC78). Anything that changes the simulation on one
  // machine only (skipping a cutscene, cheats) must stay off while a network
  // game runs.
  //
  // The frame sync object (ticked by sub_82C9C510 from the engine tick
  // sub_82770FF8) is the one at [0x837BD7CC]; its frame number is at +96 (the
  // first game's layout + 4). Its mode at +20 is 1 in the menus too, unlike
  // the first game's, so it does not tell a network game.
  inline uint32_t Load32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }

  // Players in the EA game this machine is in (its lobby and the game that
  // follows): the Plasma manager ([0x837BD7E0], sub_82C85BC8) keeps the game's
  // roster at +5904, its size at +4. 0 in the menus, 1 for a host waiting in
  // its lobby, 2 with the partner.
  inline uint32_t SessionPlayers(const uint8_t *base)
  {
    uint32_t plasma = Load32(base, 0x837BD7E0);
    uint32_t roster = plasma ? Load32(base, plasma + 5904) : 0;
    return roster ? Load32(base, roster + 4) : 0;
  }

  // A partner is connected: anything local-only (ending an in-engine
  // cinematic, cheats) must be off.
  inline bool InNetworkGame(const uint8_t *base)
  {
    return SessionPlayers(base) >= 2;
  }

  // Campaign route, game thread only.
  bool LocalStoryDlc();
  bool StoryDlcAgreed(const uint8_t *base);

  // Updated on the game thread, read by the network overlay.
  void UpdateNetworkStats(const uint8_t *base);
  bool NetworkStatsActive();
  uint32_t DesyncCount();

  // A player's frame record was replayed (sub_82C6FF88): its lockstep frame
  // (record +52, -1 = empty) and frame time (+56, whole milliseconds), the
  // step's length (frame_time.cpp). Game thread.
  void NoteReplayedFrameMs(uint32_t frame, int32_t ms);

  // rand() (sub_82D807A8) returned; `state_before` was the shared state at its
  // call. With ao2_coop_rand_log, a number taken from it goes to rand.log
  // (coop_checksum.cpp). Main thread.
  void NoteRand(PPCContext &ctx, uint8_t *base, uint32_t state_before);
  bool RandIsCosmetic(); // this thread's rand() is a stream of its own now (coop_resync.cpp)

  // Debug teleport of the partner's character to this player's
  // (coop_teleport.cpp). Any thread: ask for one (the debug menu); the
  // partner's (coop_invite.cpp TELEPORT); the last thing it did, for the menu.
  void RequestTeleport();
  void RemoteTeleport(uint32_t frame, const std::string &to, const std::string &move);
  std::string TeleportStatus();
  // Game thread, right before every UWorld::Tick (coop_checksum.cpp).
  void TeleportBeforeWorldTick(PPCContext &ctx, uint8_t *base);

  // Game thread, right before every UWorld::Tick: in a network game every
  // character counts as drawn (coop_render_sync.cpp).
  void ForceRenderedBeforeWorldTick(uint8_t *base);
  // Right after it (counts what the tick changed, render_sync.log).
  void ForceRenderedAfterWorldTick(const uint8_t *base);

  // A desync corrected from the host's state (coop_resync.cpp). Game thread:
  // before the sync tick (holds the game's count of differing frames) and right
  // before every UWorld::Tick. Network thread: a packet of the partner's. Any
  // thread: break this machine's state for a test; the last thing it did.
  void ResyncBeforeSyncTick(uint8_t *base);
  void ResyncBeforeWorldTick(PPCContext &ctx, uint8_t *base);
  void ResyncPacket(const std::string &type, uint32_t frame, const std::string &a, const std::string &b);
  void RequestTestDesync(int kind);
  std::string ResyncStatus();


  // Number of the current lockstep frame; the same on both machines while a
  // frame is simulated.
  inline uint32_t SyncFrame(const uint8_t *base)
  {
    uint32_t sync = Load32(base, 0x837BD7CC);
    return sync ? Load32(base, sync + 96) : 0;
  }
} // namespace ao2::coop
