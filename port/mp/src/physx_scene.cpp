// MP TU3: Scene::simulate can queue work (+0x44c) to a thread that is
// absent in the hang dumps. fetchResults then polls +0x444 forever.
// Select PhysX's inline path at scene creation. Both paths run 82BA5BA0
// and signal the same completion event. Do not fake a completed step.
#include "guest_call.h"

#include <rex/logging.h>

// TU3 polls fetchResults(1, false) from 8307C208 until it succeeds.
// In inline mode simulate can reject a step before setting +0x4D0.
// The previous fetch has already reset the event in that case.
extern "C" REX_FUNC(__imp__mp_sub_82BB3BA0);
extern "C" REX_FUNC(mp_sub_82BB3BA0)
{
  const auto scene = ctx.r3.u32;
  if (uint32_t(ctx.lr) == 0x8307C234 && ctx.r4.u32 == 1 && !ctx.r5.u32 &&
      !(ao2::guest::LoadU32(base, scene + 0x554) & 4) &&
      !base[scene + 0x4D0] && !base[scene + 0x4D1])
  {
    static thread_local bool reported = false;
    if (!reported)
    {
      REXLOG_INFO("MP PhysX: no pending simulation at fetch, scene {:08X}", scene);
      reported = true;
    }
    ctx.r3.u64 = 1;
    return;
  }
  __imp__mp_sub_82BB3BA0(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_82BB2450);
extern "C" REX_FUNC(mp_sub_82BB2450)
{
  // 82BA0E20 copies the descriptor to scene+0x508. 82BB2AA4 tests
  // the input flags for worker creation, 82BA8A58 tests the scene copy.
  constexpr uint32_t kDescriptorSize = 0xA4;
  constexpr uint32_t kFlags = 0x4C;
  constexpr uint32_t kSeparateThread = 4;
  const auto descriptor = ctx.r4.u32;
  const auto flags = ao2::guest::LoadU32(base, descriptor + kFlags);
  if (!(flags & kSeparateThread))
  {
    __imp__mp_sub_82BB2450(ctx, base);
    return;
  }

  const auto stack = ctx.r1.u64;
  const auto scratch = ao2::guest::ScratchStack(ctx);
  const auto copy = scratch + 256;
  std::memcpy(base + copy, base + descriptor, kDescriptorSize);
  ao2::guest::StoreU32(base, copy + kFlags, flags & ~kSeparateThread);
  REXLOG_INFO("MP PhysX: inline simulation for scene {:08X}, original flags {:08X}", ctx.r3.u32, flags);
  ctx.r1.u64 = scratch;
  ctx.r4.u64 = copy;
  __imp__mp_sub_82BB2450(ctx, base);
  ctx.r1.u64 = stack;
}
