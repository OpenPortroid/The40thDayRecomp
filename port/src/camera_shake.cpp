// camera_shake.cpp - Screen shake strength.
//
// The shakes of shots, hits and explosions are the camera modifier
// TCCameraModifier_ScreenShake of the player's AO2CameraActor:
// ApplyModifier (sub_82DB9438, vtable +308; r3 = modifier, r4 = camera
// actor, f1 = dt) takes the camera's FOVAngle (+536),
// CameraModifiers_Location (+572) and CameraModifiers_Rotation (+584, a
// float rotator in AO2's cameras), runs every shake of Shakes (+60) and the
// persistent one over them and stores them back. Here only the part the
// shakes added is kept, times ao2_camera_shake. The shake state itself is untouched, so the
// shakes play and end as before, only weaker.
//
// Online co-op: the camera's view also aims the shots of the simulation,
// which is lockstep state, so both machines use the same fixed factor
// there.
#include <bit>
#include <cmath>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "coop.h"
#include "decouple.h"
#include "guest_call.h"

REXCVAR_DEFINE_DOUBLE(ao2_camera_shake, 0.5, "Gameplay",
                      "Screen shake strength (shots, hits, explosions): 1 = as the game, 0 = none. Online co-op "
                      "always uses 0.5")
    .range(0.0, 2.0);

namespace
{
  constexpr uint32_t kFov = 536;
  constexpr uint32_t kLocation = 572;
  constexpr uint32_t kRotation = 584;
  constexpr double kOnlineScale = 0.5;

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(f));
  }
} // namespace

extern "C" REX_FUNC(__imp__sub_82DB9438);
extern "C" REX_FUNC(sub_82DB9438)
{
  ao2::decouple::LogExtraDrawCall("camera shake", ctx, base);
  uint32_t camera = ctx.r4.u32;
  float scale = float(ao2::coop::InNetworkGame(base) ? kOnlineScale : REXCVAR_GET(ao2_camera_shake));
  if (!camera || scale == 1.0f)
  {
    __imp__sub_82DB9438(ctx, base);
    return;
  }
  // FOV, location, rotation: 7 floats.
  constexpr uint32_t kOffsets[7] = {kFov,          kLocation,     kLocation + 4, kLocation + 8,
                                    kRotation,     kRotation + 4, kRotation + 8};
  float before[7];
  for (int i = 0; i < 7; ++i)
  {
    before[i] = LoadF32(base, camera + kOffsets[i]);
  }
  __imp__sub_82DB9438(ctx, base);
  for (int i = 0; i < 7; ++i)
  {
    uint32_t at = camera + kOffsets[i];
    float after = LoadF32(base, at);
    float kept = before[i] + (after - before[i]) * scale;
    if (std::isfinite(kept))
    {
      StoreF32(base, at, kept);
    }
  }
}
