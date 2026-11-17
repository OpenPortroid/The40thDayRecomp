// movie_free.cpp - A movie's last render command runs before the movie is deleted.
//
// UCodecMovieBink's BeginDestroy (sub_82914398) begins the fence at +104, and
// IsReadyForFinishDestroy (sub_82900B00) waits for it. But Close (sub_829142A8,
// vtable +332) is called after that, from UTextureMovie's FinishDestroy
// (sub_8287C438), and enqueues FreeInternal (Execute sub_82900890) behind the
// fence. The collector then deletes the codec without waiting. A rendering
// thread that is behind runs the command on freed memory, reused by then: it
// frees what it finds at +64, and the allocator crashes on that (exe+3B22C85,
// exe+3B22B09).
//
// Close now begins the fence again behind its command, and the destructor
// (sub_82960510), which the collector calls after every FinishDestroy, waits for
// the fence. The texture may run its FinishDestroy after the codec's own, so the
// readiness check alone would come too late. A Close before BeginDestroy (no fence
// yet) needs nothing: BeginDestroy's fence comes behind its command.
#include <windows.h>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "guest_call.h"

REXCVAR_DEFINE_BOOL(ao2_movie_free_wait, true, "Gameplay",
                    "A deleted movie waits for its last render command (the command crashed on the freed movie)");

namespace
{
  constexpr uint32_t kFence = 104;                         // UCodecMovieBink: the fence's pending count, allocated by BeginDestroy
  constexpr uint32_t kBeginFence = 0x828270A8;             // r3 = the count
  constexpr uint32_t kThreadedRendering = 0x83796F18;      // 0: no rendering thread, commands run at once
  constexpr uint32_t kRenderingThreadHealthy = 0x83719834; // 0: the original reports the rendering thread's exception
} // namespace

// UCodecMovieBink::Close.
extern "C" REX_FUNC(__imp__sub_829142A8);
extern "C" REX_FUNC(sub_829142A8)
{
  using ao2::guest::LoadU32;
  uint32_t fence = LoadU32(base, ctx.r3.u32 + kFence);
  __imp__sub_829142A8(ctx, base);
  if (fence && REXCVAR_GET(ao2_movie_free_wait))
  {
    ao2::guest::Call(ctx, base, kBeginFence, ao2::guest::ScratchStack(ctx), fence);
  }
}

// UCodecMovieBink's destructor.
extern "C" REX_FUNC(__imp__sub_82960510);
extern "C" REX_FUNC(sub_82960510)
{
  using ao2::guest::LoadU32;
  uint32_t fence = LoadU32(base, ctx.r3.u32 + kFence);
  if (fence && REXCVAR_GET(ao2_movie_free_wait))
  {
    while (LoadU32(base, fence) && LoadU32(base, kThreadedRendering) && LoadU32(base, kRenderingThreadHealthy))
    {
      Sleep(1);
    }
  }
  __imp__sub_82960510(ctx, base);
}
