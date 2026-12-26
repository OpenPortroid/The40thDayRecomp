// MP TU3: Scene::simulate can queue work (+0x44c) to a thread that is
// absent in the hang dumps. fetchResults then polls +0x444 forever.
// Select PhysX's inline path at scene creation. Both paths run 82BA5BA0
// and signal the same completion event. Do not fake a completed step.
#include "guest_call.h"

#include <rex/logging.h>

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
