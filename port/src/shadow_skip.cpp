// shadow_skip.cpp - Experiment: the sun's shadow cascades less often.
//
// The rendering thread spends about a fifth of its time in sub_828D2BB0
// (called only from the scene render sub_8285DA50): a loop that, for each
// shadow, sets a render target, clears it, draws the casters into it
// (sub_828D25F0, the directional light) and resolves it - the four cascades
// of the 3200x800 shadow texture. With ao2_sun_shadow_every = N the loop runs
// on every N-th scene render only (1: never, to measure what it costs at
// most; 0: always, the game as it was).
//
// Experiment only: the skipped frames keep whatever the shadow texture's
// memory holds, and their lighting uses the cascades' matrices of the frame.
#include <atomic>

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_INT32(ao2_sun_shadow_every, 0, "Debug",
                     "Experiment: render the sun's shadow cascades on every N-th frame only (0: every frame, "
                     "1: never)")
    .range(0, 8);

namespace
{
  std::atomic<uint32_t> g_scene_renders{0};
}

extern "C" REX_FUNC(__imp__sub_828D2BB0);
extern "C" REX_FUNC(sub_828D2BB0)
{
  int32_t every = REXCVAR_GET(ao2_sun_shadow_every);
  uint32_t n = g_scene_renders.fetch_add(1, std::memory_order_relaxed);
  if (every == 1 || (every > 1 && n % uint32_t(every) != 0))
  {
    return;
  }
  __imp__sub_828D2BB0(ctx, base);
}
