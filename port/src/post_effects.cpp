// post_effects.cpp - The game's own post-process effects as settings: its
// edge anti-aliasing, depth of field and motion blur (F1 menu, Graphics).
//
// The scene's post-process chain is 00_postfx_all.PostProcessChart.AO2_PostFX
// (and the _Cinematic variant): UE3 PostProcessEffect objects, among them
// TCEdgeAAEffect (an edge blur pass over the tone mapped picture), the
// EALADepthOfFieldEffect (the blur in front of and behind the focus when
// aiming and in the scenes; the DOFAndBloomEffect next to it is mostly bloom)
// and TCMotionBlurEffect (MotionBlurAmount +104, 0.5 in the game). An effect
// whose PostProcessEffect.bShowInGame (+60, bit 0x40000000) is clear is left
// out of the rendering - the switch used here.
//
// What is rendered is not the package's chain but a copy of it: each local
// player (GEngine +820, the players array) has PlayerPostProcessChains (+124,
// Transient.PostProcessChain_N, duplicated from the package's with their own
// effects) and PlayerPostProcess (+120, the chain the scene renders, which
// lists those effects). Only effects reachable from there are set: the
// package's stay as they are, so a chain copied later (a level load, a
// scene) starts from the game's values. The value an effect had is kept by
// its class and name (the copies keep the package's names: one record per
// effect of the chart), so it can be put back when a setting returns to the
// game's.
//
// Every second, and right after a setting moved, on the game thread.
// Render-only state: the online co-op lockstep does not see these objects.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <map>
#include <tuple>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "guest_call.h"
#include "post_effects.h"
#include "mp_mode.h"
#include "ue3_reflect.h"

REXCVAR_DEFINE_INT32(ao2_antialiasing, 1, "GPU",
                     "Anti-aliasing: 0 = off, 1 = the game's edge anti-aliasing, 2 = FXAA (the port's, in place of "
                     "the game's)")
    .range(0, 2);
REXCVAR_DEFINE_BOOL(ao2_depth_of_field, true, "GPU",
                    "Depth of field: the game's blur in front of and behind the focus (aiming, scenes)");
REXCVAR_DEFINE_DOUBLE(ao2_motion_blur, 1.0, "GPU", "Motion blur strength: 1 = the game's, 0 = off, up to 2")
    .range(0.0, 2.0);
REXCVAR_DEFINE_BOOL(ao2_hdr_adaptive_range, false, "GPU",
                   "Let the game's luminance histogram change the HDR scene encoding range");

namespace
{
  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  constexpr uint32_t kName = 44, kClass = 52;
  constexpr uint32_t kShowFlags = 60;          // PostProcessEffect bools
  constexpr uint32_t kShowInGame = 0x40000000; // bShowInGame
  constexpr uint32_t kMotionBlurAmount = 104;  // TCMotionBlurEffect.MotionBlurAmount
  constexpr uint32_t kPlayers = 820;           // GEngine.GamePlayers (data, count)
  constexpr uint32_t kEveryFrames = 60;
  constexpr uint32_t kHdrRangeMode = 0x83719CB0;

  void ApplyHdrRange(uint8_t *base)
  {
    // The view setup at 0x8285DD68 uses the histogram's range and exponent
    // when this mode is nonzero. Mode zero selects the game's fallback
    // range (8, resolve exponent -2) without skipping tone mapping or bloom.
    static const uint32_t guest_mode = LoadU32(base, kHdrRangeMode);
    uint32_t mode = REXCVAR_GET(ao2_hdr_adaptive_range) ? guest_mode : 0;
    if (LoadU32(base, kHdrRangeMode) != mode)
    {
      StoreU32(base, kHdrRangeMode, mode);
    }
  }

  bool WideSplitScreen(int32_t player_count)
  {
    return player_count > 1 && ao2::aspect::GuestWidth() * 9 > ao2::aspect::GuestHeight() * 16;
  }

  enum Kind : uint8_t
  {
    kEdgeAA,
    kDepthOfField,
    kMotionBlur,
    kKinds
  };

  struct Settings
  {
    int32_t aa = 1;
    bool dof = true;
    double blur = 1.0;
    bool operator==(const Settings &) const = default;
  };

  // The game's values of an effect, by class and name (FName index, number).
  struct Original
  {
    bool shown = true;
    uint32_t amount = 0; // MotionBlurAmount's bits
  };
  std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Original> g_originals;

  int32_t Offset(const uint8_t *base, const char *cls, const char *prop, int32_t fallback)
  {
    int32_t at = ao2::ue3::PropertyOffset(base, cls, prop);
    return at > 0 ? at : fallback;
  }

  void Apply(uint8_t *base, uint32_t effect, Kind kind, const Settings &s)
  {
    auto key = std::make_tuple(LoadU32(base, effect + kClass), LoadU32(base, effect + kName),
                               LoadU32(base, effect + kName + 4));
    auto [it, fresh] = g_originals.try_emplace(key);
    Original &o = it->second;
    if (fresh)
    {
      o.shown = (LoadU32(base, effect + kShowFlags) & kShowInGame) != 0;
      o.amount = kind == kMotionBlur ? LoadU32(base, effect + kMotionBlurAmount) : 0;
    }
    bool shown = o.shown;
    switch (kind)
    {
    case kEdgeAA:
      // With FXAA too: its resolve is where the FXAA goes; the renderer
      // skips its draw then (renderer.cpp, Port post effects).
      shown = shown && s.aa != 0;
      break;
    case kDepthOfField:
      shown = shown && s.dof;
      break;
    case kMotionBlur:
    {
      // This pass also draws the damage border. Zero only the blur amount.
      uint32_t amount = s.blur == 1.0 ? o.amount : std::bit_cast<uint32_t>(std::bit_cast<float>(o.amount) * float(s.blur));
      if (LoadU32(base, effect + kMotionBlurAmount) != amount)
      {
        StoreU32(base, effect + kMotionBlurAmount, amount);
      }
      break;
    }
    default:
      break;
    }
    uint32_t flags = LoadU32(base, effect + kShowFlags);
    uint32_t want = shown ? (flags | kShowInGame) : (flags & ~kShowInGame);
    if (want != flags)
    {
      StoreU32(base, effect + kShowFlags, want);
    }
  }

  // The effects of a chain (PostProcessChain.Effects).
  void ApplyChain(uint8_t *base, uint32_t chain, int32_t effects_at, const uint32_t (&classes)[kKinds],
                  const Settings &s)
  {
    if (!ao2::ue3::IsLive(base, chain))
    {
      return;
    }
    if (ao2::mp::IsVersus() && !ao2::ue3::IsA(base, chain, ao2::ue3::FindClass(base, "PostProcessChain")))
      return;
    uint32_t data = LoadU32(base, chain + effects_at);
    int32_t count = int32_t(LoadU32(base, chain + effects_at + 4));
    for (int32_t i = 0; data && i < std::min(count, 64); ++i)
    {
      uint32_t effect = LoadU32(base, data + 4 * uint32_t(i));
      if (!ao2::ue3::IsLive(base, effect))
      {
        continue;
      }
      uint32_t cls = LoadU32(base, effect + kClass);
      for (int k = 0; k < kKinds; ++k)
      {
        if (cls && cls == classes[k])
        {
          Apply(base, effect, Kind(k), s);
          break;
        }
      }
    }
  }
} // namespace

namespace ao2::post
{
  void GameThreadTick(PPCContext &, uint8_t *base)
  {
    static uint32_t frames = 0;
    static Settings applied{};
    static bool ever = false;
    const uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    if (engine)
    {
      ApplyHdrRange(base);
    }
    const int32_t player_count = engine ? int32_t(LoadU32(base, engine + kPlayers + 4)) : 0;
    Settings s{std::clamp(int32_t(REXCVAR_GET(ao2_antialiasing)), 0, 2), bool(REXCVAR_GET(ao2_depth_of_field)),
               std::clamp(double(REXCVAR_GET(ao2_motion_blur)), 0.0, 2.0)};
    // Camera transitions can also smear the bottom of a wide split-screen
    // view through the ordinary motion blur pass. Keep the saved setting so
    // it can take effect again when either the aspect or player count changes.
    if (WideSplitScreen(player_count))
    {
      s.blur = 0.0;
    }
    // Nothing to do while every setting is the game's and nothing was changed.
    if (!ever && s == Settings{})
    {
      return;
    }
    if (s == applied && ++frames < kEveryFrames)
    {
      return;
    }
    frames = 0;
    const uint32_t players = engine ? LoadU32(base, engine + kPlayers) : 0;
    const uint32_t classes[kKinds] = {ao2::ue3::FindClass(base, "TCEdgeAAEffect"),
                                      ao2::ue3::FindClass(base, "EALADepthOfFieldEffect"),
                                      ao2::ue3::FindClass(base, "TCMotionBlurEffect")};
    if (!players || player_count <= 0 || (!classes[0] && !classes[1] && !classes[2]))
    {
      return; // no game yet
    }
    int32_t post_process = Offset(base, "LocalPlayer", "PlayerPostProcess", 120);
    int32_t chains_at = Offset(base, "LocalPlayer", "PlayerPostProcessChains", 124);
    int32_t effects_at = Offset(base, "PostProcessChain", "Effects", 60);
    ever = true;
    applied = s;
    for (int32_t p = 0; p < std::min(player_count, 4); ++p)
    {
      uint32_t player = LoadU32(base, players + 4 * uint32_t(p));
      if (!ao2::ue3::IsLive(base, player))
      {
        continue;
      }
      ApplyChain(base, LoadU32(base, player + uint32_t(post_process)), effects_at, classes, s);
      uint32_t data = LoadU32(base, player + uint32_t(chains_at));
      int32_t count = int32_t(LoadU32(base, player + uint32_t(chains_at) + 4));
      for (int32_t i = 0; data && i < std::min(count, 8); ++i)
      {
        ApplyChain(base, LoadU32(base, data + 4 * uint32_t(i)), effects_at, classes, s);
      }
    }
  }
} // namespace ao2::post

// The Dash modifier starts a separate radial blur using RadialBlur_Velocity.
// Its wide split-screen pass can smear the bottom of the frame. Skip only
// that fade-in while two local views share a viewport wider than 16:9.
extern "C" REX_FUNC(__imp__sub_823B0F30);
extern "C" REX_FUNC(sub_823B0F30)
{
  if (ctx.lr == 0x82615374)
  {
    const uint32_t engine = ao2::guest::LoadU32(base, ao2::guest::kEngine);
    if (engine && WideSplitScreen(int32_t(LoadU32(base, engine + kPlayers + 4))))
    {
      return;
    }
  }
  __imp__sub_823B0F30(ctx, base);
}

#if AO40_HAS_MP
#include "../mp/src/mp_mouse.h"
#include <rex/logging.h>

// MP lacks the campaign's global range switch. Select the stock fallback
// at 0x832C3944 for each view without changing its histogram state.
void VersusHdrRange(PPCRegister &adaptive)
{
  if (!REXCVAR_GET(ao2_hdr_adaptive_range))
  {
    adaptive.u64 = 0;
  }
}

void SampleGuestProgress(const uint8_t *base);
void VersusSyncSample(const uint8_t *base);

// MP CalcSceneView supplies the LocalPlayer directly. Only inspect the
// active per-player chain. There is no dependency on the SP GEngine or HDR.
extern "C" REX_FUNC(__imp__mp_sub_830981B0);
extern "C" REX_FUNC(mp_sub_830981B0)
{
  using namespace ao2::ue3;
  const auto player = ctx.r3.u32;
  mp_mouse::SetLocalController(player ? LoadU32(base, player + 64) : 0);
  SampleGuestProgress(base);
  VersusSyncSample(base);
  static uint32_t lastPlayer = 0, frames = 0;
  static Settings previous{};
  Settings s{REXCVAR_GET(ao2_antialiasing), REXCVAR_GET(ao2_depth_of_field), REXCVAR_GET(ao2_motion_blur)};
  if (player && (player != lastPlayer || s != previous || ++frames >= kEveryFrames))
  {
    frames = 0;
    previous = s;
    lastPlayer = player;
    if (IsLive(base, player) && IsA(base, player, FindClass(base, "LocalPlayer")))
    {
      int32_t flags = 0;
      uint32_t mask = 0;
      const int32_t chain = PropertyOffset(base, "LocalPlayer", "PlayerPostProcess");
      const int32_t effects = PropertyOffset(base, "PostProcessChain", "Effects");
      if (chain > 0 && effects > 0 && BoolProperty(base, "PostProcessEffect", "bShowInGame", flags, mask) &&
          flags == kShowFlags && mask == kShowInGame)
      {
        const uint32_t classes[kKinds] = {
            FindClass(base, "TCEdgeAAEffect"), FindClass(base, "EALADepthOfFieldEffect"),
            PropertyOffset(base, "TCMotionBlurEffect", "MotionBlurAmount") == kMotionBlurAmount
                ? FindClass(base, "TCMotionBlurEffect") : 0u};
        static bool logged = false;
        if (!logged)
        {
          REXLOG_INFO("Versus post effects: chain +{}, effects +{}, AA {:08X}, DoF {:08X}, blur {:08X}",
                      chain, effects, classes[0], classes[1], classes[2]);
          logged = true;
        }
        ApplyChain(base, LoadU32(base, player + chain), effects, classes, s);
      }
    }
  }
  __imp__mp_sub_830981B0(ctx, base);
}
#endif
