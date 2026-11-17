// fence_wait.cpp - Render command fence waits that cannot miss the wakeup.
//
// FRenderCommandFence::Wait (sub_828297A0, r3 = fence, r4 = fences allowed
// to stay pending) loops "while the fence's pending count > allowed: the
// fence's FEvent Wait(INFINITE)". The fence command (sub_82823A10) on the
// rendering thread decrements the count and then calls the event's Pulse:
// NtPulseEvent, a Win32 PulseEvent in the runtime. A pulse releases only the
// threads waiting at that instant - not one that has checked the count and is
// about to wait, nor one taken out of its wait for a moment by a kernel APC
// (SuspendThread, a profiler) - so the game thread could wait forever on a
// count already at 0: the game froze, the GPU idle, the rendering thread
// sleeping on an empty command buffer.
//
// The wait now gives up after a millisecond and looks at the count again. A
// lost pulse costs at most that.
#include <windows.h>

#include <atomic>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "guest_call.h"

REXCVAR_DEFINE_BOOL(ao2_fence_wait_timeout, true, "Gameplay",
                    "Render command fence waits look at the fence again every millisecond (a lost wakeup froze the game)");

namespace
{
  constexpr uint32_t kRenderingThreadHealthy = 0x83719834; // 0: the original reports the rendering thread's exception
  constexpr uint32_t kEventWait = 20;                      // FEvent vtable: Wait(ms), true when signaled
  constexpr uint32_t kWaitMs = 1;

  std::atomic<uint32_t> g_missed{0};
} // namespace

// FRenderCommandFence::Wait.
extern "C" REX_FUNC(__imp__sub_828297A0);
extern "C" REX_FUNC(sub_828297A0)
{
  using ao2::guest::LoadU32;
  uint32_t fence = ctx.r3.u32;
  uint32_t allowed = ctx.r4.u32;
  if (!REXCVAR_GET(ao2_fence_wait_timeout))
  {
    __imp__sub_828297A0(ctx, base);
    return;
  }
  while (LoadU32(base, fence) > allowed)
  {
    if (LoadU32(base, kRenderingThreadHealthy) == 0)
    {
      __imp__sub_828297A0(ctx, base);
      return;
    }
    uint32_t event = LoadU32(base, fence + 4);
    uint32_t wait = LoadU32(base, LoadU32(base, event) + kEventWait);
    bool signaled = ao2::guest::Call(ctx, base, wait, ao2::guest::ScratchStack(ctx), event, kWaitMs) != 0;
    if (!signaled && LoadU32(base, fence) <= allowed)
    {
      uint32_t missed = g_missed.fetch_add(1) + 1;
      if ((missed & (missed - 1)) == 0)
      {
        REXLOG_INFO("fence_wait: {} lost fence wakeups caught", missed);
      }
    }
  }
}
