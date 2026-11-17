// coop_reload.cpp - Online co-op: the checkpoint reload after a death no longer ends the game.
//
// When the players fail (the downed one bled out), the game asks both machines
// to reload the checkpoint on one lockstep frame X: a pending request (+8 set,
// +12 = X) that the native sub_82DDDF70 checks every tick and carries out on
// frame X with sub_82DDDDB0 - LoadingCoin.bik, the load (about a second on a
// fast PC), then the network sync point sub_82C9AB98 -> the barrier
// sub_82C99FA0, where each machine waits for the other's arrival for at most
// 60 s of real time and then ends the network game
// (GameManagerHostedGame::EndGame: "Игра прервана", both back to single play).
//
// The native does not carry the request out while the frame sync object's
// +320 is set: "the partner is late" (sub_82C9C510 sets it after waiting 1.0 s
// for the partner's frame record and shows the waiting screen). That made a
// race: the machine a frame ahead reached X first and loaded for a second, and
// its frame record the other one still needed sat in the Plasma manager's
// queue until the barrier pumped the network - after the load. The one behind
// waited that second, set +320, put the reload off in its world tick of X, and
// the frame never moved on again (the other machine sat in the barrier and
// sent nothing): the barrier ran out and the game ended a minute after the
// death. On one PC about one death in three; a slower load or a real network
// makes it likelier.
//
// So before the load the network is pumped once (sub_82C992F8, what the
// barrier and the sync tick's wait call): the queued record goes out, the
// partner simulates X in time and reloads on X too. (Letting a reload held back
// by +320 go ahead instead kept the game but desynced it for good: the sync
// tick that waited returns early, and the frame records stayed a frame apart.)
// --ao2_coop_reload_pump=false turns it off; coop_reload.log has every reload
// request, the pumps and a reload held back by +320 (the race again).
#include "coop.h"
#include "guest_call.h"
#include "log_files.h"

#include <cstdarg>
#include <cstdio>

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(ao2_coop_reload_pump, true, "Online",
                    "Online co-op: the network is pumped before the checkpoint reload after a death, so the partner "
                    "reloads on the same frame (without it the game sometimes ended a minute after a death)");

namespace
{
  constexpr uint32_t kFrameSync = 0x837BD7CC;
  constexpr uint32_t kPlasma = 0x837BD7E0;
  constexpr uint32_t kPlasmaUpdate = 0x82C992F8; // (plasma manager): sends and receives
  constexpr uint32_t kLatePartner = 320;         // sync object: the partner was waited for over a second
  constexpr uint32_t kFrame = 96;                // sync object: the lockstep frame

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("coop_reload.log");
    if (!f)
    {
      return;
    }
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  int32_t Frame(const uint8_t *base)
  {
    uint32_t sync = ao2::coop::Load32(base, kFrameSync);
    return sync ? int32_t(ao2::coop::Load32(base, sync + kFrame)) : 0;
  }
} // namespace

// The pending checkpoint reload (r3: +8 set, +12 the lockstep frame, -1 = any):
// only logged.
extern "C" REX_FUNC(__imp__sub_82DDDF70);
extern "C" REX_FUNC(sub_82DDDF70)
{
  static uint32_t logged_at = 0xFFFFFFFF;
  static bool held_logged = false;
  uint32_t request = ctx.r3.u32;
  uint32_t sync = ao2::coop::Load32(base, kFrameSync);
  if (!sync || !ao2::coop::Load32(base, request + 8))
  {
    __imp__sub_82DDDF70(ctx, base);
    return;
  }
  uint32_t at = ao2::coop::Load32(base, request + 12);
  uint32_t late = ao2::coop::Load32(base, sync + kLatePartner);
  if (at != logged_at)
  {
    logged_at = at;
    held_logged = false;
    Log("reload asked for frame %d (now %d, network %d)", int32_t(at), Frame(base), ao2::coop::InNetworkGame(base));
  }
  __imp__sub_82DDDF70(ctx, base);
  if (!ctx.r3.u32 && late && int32_t(at) == Frame(base) && !held_logged)
  {
    held_logged = true;
    Log("frame %d: the reload is held back by the late-partner pause - the race (the partner's barrier will end "
        "the game in 60 s)", Frame(base));
  }
}

// The checkpoint reload itself.
extern "C" REX_FUNC(__imp__sub_82DDDDB0);
extern "C" REX_FUNC(sub_82DDDDB0)
{
  uint32_t plasma = ao2::coop::Load32(base, kPlasma);
  if (REXCVAR_GET(ao2_coop_reload_pump) && plasma && ao2::coop::InNetworkGame(base))
  {
    ao2::guest::Call(ctx, base, kPlasmaUpdate, ao2::guest::ScratchStack(ctx), plasma);
    Log("frame %d: reload, the network pumped first", Frame(base));
  }
  else
  {
    Log("frame %d: reload", Frame(base));
  }
  __imp__sub_82DDDDB0(ctx, base);
}
