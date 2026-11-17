// limiter_wait.cpp - The frame limiter sleeps instead of spinning.
//
// The engine's frame limiter (sub_8276EB90, the game thread, once a frame)
// waits until 1 / rate has passed since the last frame's time (double at
// 0x837915B8; "now" is kept at 0x837619B8): a long wait begins with
// appSleep(wait - 2 ms) in whole milliseconds, and the rest - or all of a
// short wait - is the loop "now = appSeconds(); appSleep(0)". The yield
// returns at once here, so the game thread kept a core busy for the last
// milliseconds of every frame (half a core at 120 FPS, a whole one at 240).
//
// With ao2_fps_unlock the rate is ao2_fps_target (midasm hook), so the end of
// the wait is known inside appSleep: both calls sleep on a high-resolution
// timer until shortly before it and leave the last fraction of a millisecond
// to the engine's loop, which ends the frame at the exact time as before.
#include <windows.h>

#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "decouple.h"

REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DEFINE_BOOL(ao2_limiter_sleep, true, "Gameplay",
                    "The frame limiter of ao2_fps_unlock sleeps until the frame's time instead of spinning on a core");

REXCVAR_DEFINE_INT32(ao2_limiter_spin_us, 600, "Gameplay",
                     "ao2_limiter_sleep: microseconds before the frame's time left to the engine's loop (the "
                     "sleep may end that late without the frame being late)")
    .range(0, 5000);

int32_t FpsTarget();

namespace
{
  constexpr uint32_t kLastFrameSeconds = 0x837915B8; // double
  constexpr uint32_t kNowSeconds = 0x837619B8;       // double
  constexpr uint32_t kAfterLongSleep = 0x8276ECC8;   // return address of appSleep(wait - 2 ms)
  constexpr uint32_t kAfterYield = 0x8276ED00;       // return address of the loop's appSleep(0)

  double LoadDouble(uint8_t *base, uint32_t address)
  {
    uint64_t bits = __builtin_bswap64(*reinterpret_cast<volatile uint64_t *>(base + address));
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }

  void SleepSeconds(double seconds)
  {
    thread_local HANDLE timer =
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    LARGE_INTEGER due;
    due.QuadPart = -LONGLONG(seconds * 1e7);
    if (timer && due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
    {
      WaitForSingleObject(timer, INFINITE);
    }
  }

  // appSleep called by the frame limiter: true if the wait was done here.
  bool LimiterSleep(PPCContext &ctx, uint8_t *base)
  {
    if ((ctx.lr != kAfterYield && ctx.lr != kAfterLongSleep) || !REXCVAR_GET(ao2_fps_unlock) ||
        !REXCVAR_GET(ao2_limiter_sleep))
    {
      return false;
    }
    double remaining = LoadDouble(base, kLastFrameSeconds) + 1.0 / double(FpsTarget()) - LoadDouble(base, kNowSeconds);
    double spin = double(REXCVAR_GET(ao2_limiter_spin_us)) * 1e-6;
    if (!(remaining > spin) || remaining > 0.1)
    {
      // The loop's turn (a yield), or not the wait this is meant for.
      return ctx.lr == kAfterLongSleep && remaining <= spin;
    }
    SleepSeconds(remaining - spin);
    return true;
  }
} // namespace

// appSleep(seconds f1). Also the co-op wait's draws of ao2_decouple
// (decouple.cpp).
extern "C" REX_FUNC(__imp__sub_82CFC748);
extern "C" REX_FUNC(sub_82CFC748)
{
  if (LimiterSleep(ctx, base) || ao2::decouple::WaitSleep(ctx, base))
  {
    return;
  }
  __imp__sub_82CFC748(ctx, base);
}
