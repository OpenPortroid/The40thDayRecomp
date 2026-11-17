// d3d_wait.cpp - The game's D3D waits for the GPU sleep instead of spinning.
//
// The console's D3D waits for the GPU (a fence: sub_82EBF928, room in the
// command ring, the swap) in loops of "has it happened? - sub_82EB01C0",
// where sub_82EB01C0 burns a few cycles and checks for a hung GPU. What they
// wait for is written to guest memory by the GPU command thread: the fence
// number (scratch register writeback), the ring's read pointer, an interrupt.
// The rendering thread releases the device every time it runs out of
// commands, which waits for the GPU to finish all it was given (sub_82EC0528):
// half a core at 120 FPS went into that loop.
//
// The step now sleeps until the GPU command thread reports progress (or a
// millisecond passes: the loops also end for reasons no one reports).
#include <windows.h>

#include <atomic>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "d3d_wait.h"

REXCVAR_DEFINE_BOOL(ao2_d3d_wait_sleep, true, "Gameplay",
                    "The game's D3D waits for the GPU sleep instead of spinning on a core");

namespace
{
  constexpr DWORD kMaxSleepMs = 1;

  // Progress reports of the GPU command thread (the address waited on).
  std::atomic<uint32_t> g_progress{0};
  std::atomic<uint32_t> g_sleeping{0};
} // namespace

namespace ao2::gpu
{
  void NotifyGuestProgress()
  {
    g_progress.fetch_add(1);
    if (g_sleeping.load())
    {
      WakeByAddressAll(&g_progress);
    }
  }
} // namespace ao2::gpu

// One step of a D3D wait loop (r3 = the wait's state; returns 0 to give up).
extern "C" REX_FUNC(__imp__sub_82EB01C0);
extern "C" REX_FUNC(sub_82EB01C0)
{
  __imp__sub_82EB01C0(ctx, base);
  if (!ctx.r3.u32 || !REXCVAR_GET(ao2_d3d_wait_sleep))
  {
    return;
  }
  // Progress as of the end of this thread's previous step: anything reported
  // since then was not seen by the caller's check that led here.
  thread_local uint32_t seen = 0;
  uint32_t progress = g_progress.load();
  if (progress == 0)
  {
    return; // not the native renderer: nothing reports progress
  }
  if (progress == seen)
  {
    g_sleeping.fetch_add(1);
    WaitOnAddress(&g_progress, &seen, sizeof(seen), kMaxSleepMs);
    g_sleeping.fetch_sub(1);
  }
  seen = g_progress.load();
}
