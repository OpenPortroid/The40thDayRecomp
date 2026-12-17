// midasm_hooks.cpp - Game logic patches applied through codegen mid-asm hooks
// (midasm_hooks.toml; the generated code declares them itself).
#include <algorithm>
#include <cstdio>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/runtime.h>

#include "coop.h"
#include "game_constants.h"

REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(int32_t, ao2_fps_target);
REXCVAR_DECLARE(int32_t, ao2_present_interval);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_vblank_hz);

REXCVAR_DEFINE_BOOL(ao2_fps_log, false, "Debug", "Log the frame limiter's rate and wait (fps_limiter.log)");

// Frame rate cap of the unlocked game (also the renderer's frame pacing).
int32_t FpsTarget()
{
  return std::clamp(REXCVAR_GET(ao2_fps_target), 20, 1000);
}

// Frame limiter: f0 was just loaded with K; the limiter then waits for
// (K / f1) - elapsed(f30). K = f1 / target makes the frame time at least
// 1 / target (never zero: see midasm_hooks.toml).
void AO2FrameLimiterHook(PPCRegister &f0, PPCRegister &f1, PPCRegister &f30)
{
  if (REXCVAR_GET(ao2_fps_log))
  {
    static FILE *log = std::fopen("fps_limiter.log", "w");
    static int lines = 0;
    if (log && lines < 2000 && (++lines % 20) == 1)
    {
      std::fprintf(log, "K=%g rate=%g elapsed=%g ms\n", f0.f64, f1.f64, f30.f64 * 1000.0);
      std::fflush(log);
    }
  }
  if (!REXCVAR_GET(ao2_fps_unlock) || !(f1.f64 > 0.0))
  {
    return;
  }
  f0.f64 = f1.f64 / double(FpsTarget());
}

// VdSwap presentation interval: 0 = immediate, 1 = every vblank, 2 = every
// other vblank. Unlocked: every vblank while the cap fits the vblank rate,
// immediate above it (ao2_present_interval overrides).
void AO2PresentIntervalHook(PPCRegister &r11)
{
  if (!REXCVAR_GET(ao2_fps_unlock))
  {
    return;
  }
  int32_t interval = REXCVAR_GET(ao2_present_interval);
  if (interval < 0)
  {
    int32_t target = FpsTarget();
    int32_t vblank = REXCVAR_GET(ao2_native_gpu_vblank_hz);
    interval = target <= vblank / 2 ? 2 : (target <= vblank ? 1 : 0);
  }
  r11.u64 = static_cast<uint64_t>(std::min(interval, 2));
}

// On a wide viewport, use the available height for the loading UI and coin.
// On this branch r3 is the viewport height and r22 is the 16:9 stage height.
void AO2MovieLayoutHook(PPCRegister &viewport_height, PPCRegister &stage_height, PPCRegister &top)
{
  if (viewport_height.u32 < stage_height.u32)
  {
    stage_height.u64 = viewport_height.u32;
    top.f64 = 0.0;
  }
}

void AO2MovieQuadHook(PPCRegister &width, PPCRegister &height, PPCRegister &left)
{
  const uint32_t fitted_width = height.u32 * 16 / 9;
  if (fitted_width < width.u32)
  {
    left.f64 = (width.u32 - fitted_width) * 0.5;
    width.u64 = fitted_width;
  }
}

namespace
{
  thread_local bool t_coop_camera = false;
}

// The camera preset affects aim and therefore the lockstep simulation.
// Both peers select the Xbox widescreen preset even if their windows differ.
void AO2CoopCameraAspectHook(PPCRegister &aspect)
{
  if (t_coop_camera)
  {
    aspect.f64 = 16.0 / 9.0;
  }
}

bool AO2MissingAttachmentScene(PPCRegister &scene)
{
  return scene.u32 == 0;
}

bool AO2InvalidSceneVtable(PPCRegister &table)
{
  // Both slots must fit in the title image. A stale scene in 1.0.5
  // contained 0x54494748, so the existing null scene check passed.
  return (table.u32 & 3) || table.u32 < GameConstants::kImageBase ||
         table.u32 > GameConstants::kImageEnd - 140;
}

bool AO2MissingUpdateTarget(PPCRegister &object)
{
  // sub_827B8200 calls through [target + 76] without a null check.
  // Take the caller's existing no-update branch before it sets bit 31.
  const auto *base = rex::Runtime::instance()->virtual_membase();
  const uint32_t target = ao2::coop::Load32(base, object.u32);
  return !target || !ao2::coop::Load32(base, target + 76);
}

extern "C" REX_FUNC(__imp__sub_8243BF40);
extern "C" REX_FUNC(sub_8243BF40)
{
  const bool outer = t_coop_camera;
  t_coop_camera = ao2::coop::SessionPlayers(base) != 0;
  __imp__sub_8243BF40(ctx, base);
  t_coop_camera = outer;
}
