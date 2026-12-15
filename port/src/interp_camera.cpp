// interp_camera.cpp - The camera drawn between simulation steps (the first
// game's port's approach).
//
// With ao2_decouple (decouple.cpp) the world changes only on simulation
// steps; a frame drawn between them would show the same view again. Here
// the view of every drawn frame is placed between the views of the last two
// steps by how far the frame is past the last one (decouple Alpha): the
// picture runs one step behind and the camera moves on every frame.
//
// ULocalPlayer::CalcSceneView (sub_82BC9230, r3 = local player, r5 = view
// location, r6 = view rotation as ints) turns the rotation into floats on
// its stack (sp + 256: pitch, yaw, roll, 65536 = 360 degrees), gets the view
// point from the player controller (its vtable +1092, GetPlayerViewPoint:
// r4 = location, r5 = that float rotation) and then the field of view
// (sub_82902FC0, r3 = controller -> f1, returning to 0x82BC94CC); only
// after that does it turn them into the view (and the ints at r6). So the
// field of view call is where the drawn view is replaced - only inside
// CalcSceneView, which the simulation never reads.
//
// The first view of a new step is that step's; jumps (camera cuts,
// teleports, respawns) are not interpolated. A step whose view did not
// change at all is not a new view: cutscene cameras move only every few
// steps, and taken as a stop on the steps between they shook the picture -
// the view then goes from the one before the last change to the last over
// as many steps as were between them (that many steps behind).
//
// Local camera prediction (ao2_predict_camera): the drawn view then also
// gets this player's mouse turn the simulation has not applied yet
// (mouse_aim.cpp PredictedTurn - online most of it is the input delay). The
// third-person camera orbits the character, so its location is turned with
// it around the pawn (Controller.Pawn +528, Actor.Location +240; skipped
// when that point is not near the camera) - the pawn as drawn, between its
// places on the last two steps when interpolated, or its current position.
// Prediction also works without decoupling or camera interpolation.
//
// The same call widens the drawn field of view by ao2_fov (WidenFov), with
// or without the decoupled simulation; the camera's own FOV (which the mouse
// sensitivity and the aiming read) stays the game's.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "coop.h"
#include "decouple.h"
#include "guest_call.h"
#include "log_files.h"
#include "mouse_aim.h"
#include "ue3_reflect.h"

REXCVAR_DEFINE_BOOL(ao2_interp_camera, true, "Gameplay",
                    "With ao2_decouple: draw the camera between simulation steps (smooth at any frame rate, "
                    "one step behind)");
REXCVAR_DEFINE_BOOL(ao2_predict_camera_orbit, true, "Input",
                    "With ao2_predict_camera: turn the camera location around the character with the predicted "
                    "turn (as the third-person camera orbits it)");
REXCVAR_DEFINE_INT32(ao2_interp_debug, 0, "Debug",
                     "Log this many interpolated views (step, alpha, yaw in and out) to interp.log");
REXCVAR_DEFINE_INT32(ao2_scope_trace_frames, 2400, "Debug",
                     "Log up to this many scope frames to scope_view.log and scope_present.log (0 = off)");

REXCVAR_DEFINE_DOUBLE(ao2_fov, 70.0, "Gameplay",
                      "Field of view of the on-foot camera in degrees (horizontal; 70 = the game's). Aiming and "
                      "the other cameras are widened alike, the scenes keep theirs")
    .range(50.0, 120.0);

namespace
{
  constexpr uint32_t kAfterFov = 0x82BC94CC;   // return address of CalcSceneView's field of view call
  constexpr uint32_t kMainSceneView = 0x82BD52CC;
  thread_local bool t_unconstrained_scope = false;
  thread_local bool t_full_frame_cinematic = false;
  constexpr uint32_t kViewRotation = 256;      // CalcSceneView's float rotation, from its stack pointer
  constexpr uint32_t kViewWidth = 216, kViewHeight = 220;
  constexpr uint32_t kPlayerOrigin = 104, kPlayerSize = 112;

  // Farther than this between two steps: a cut, not a move.
  constexpr float kMaxMove = 1500.0f;         // world units
  constexpr uint32_t kMaxGap = 4;             // steps between the changes of a moving view
  constexpr float kMaxTurn = 65536.0f / 6.0f; // rotator units (60 degrees)
  constexpr float kMaxFovChange = 40.0f;      // degrees
  constexpr float kMaxOrbitRadius = 1500.0f;  // world units
  // The 1x aim sits at 40 degrees and shot shake can move it to either
  // side of that value. Leave room between it and the magnified lens.
  constexpr double kMagnifiedScopeFov = 35.0;

  constexpr uint32_t kControllerPawn = 528;
  constexpr uint32_t kActorLocation = 240;

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::bit_cast<float>(std::byteswap(v));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    uint32_t v = std::byteswap(std::bit_cast<uint32_t>(f));
    std::memcpy(base + addr, &v, 4);
  }
  uint32_t LoadU32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }

  struct View
  {
    float location[3] = {};
    float rotation[3] = {};
    float fov = 0;
    bool has = false;
    bool scoped = false;
    uint32_t pawn = 0;
    float pawn_location[3] = {};
  };

  // The views of one local player at its last two changes.
  struct PlayerViews
  {
    uint32_t player = 0;
    uint32_t caller = 0;
    uint32_t controller = 0;
    uint32_t step = 0;     // the last step a view was made on
    bool new_step = false; // its first view is not looked at yet
    bool missed = true;    // steps without a view before it
    uint32_t cur_step = 0; // the step cur was made on
    uint32_t gap = 1;      // steps from prev to cur
    View prev, cur;
    bool cut = true; // prev is no use (first step, or a jump)
  };
  PlayerViews g_players[12]; // four local players, three CalcSceneView callers

  // The local player and the location CalcSceneView is making (game thread).
  thread_local uint32_t t_view_player = 0;
  thread_local uint32_t t_view_location = 0;
  thread_local uint32_t t_view_caller = 0;

  FILE *InterpLog()
  {
    static FILE *f = ao2::OpenLogFile("interp.log");
    return f;
  }

  bool TraceViewEnabled()
  {
    static int last_limit = 0;
    static int left = 0;
    const int limit = REXCVAR_GET(ao2_interp_debug);
    if (limit != last_limit)
    {
      last_limit = limit;
      left = limit;
    }
    if (left <= 0)
    {
      return false;
    }
    --left;
    return true;
  }

  void DebugView(const uint8_t *base, uint32_t controller, uint32_t location, uint32_t rotation, float yaw_in,
                 float pitch_in, double alpha, bool native, float orbit, bool scoped, double fov)
  {
    FILE *f = InterpLog();
    if (!f)
    {
      return;
    }
    LARGE_INTEGER t, freq;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&freq);
    std::fprintf(f, "%.3f step %u sync %u ctrl %08X view %08X extra %d native %d slow %d scope %d "
                    "fov %.3f alpha %.3f yaw %.1f -> %.1f pitch %.1f -> %.1f eye %.2f %.2f %.2f orbit %.0f\n",
                 double(t.QuadPart) * 1000.0 / double(freq.QuadPart), ao2::decouple::WorldStep(),
                 ao2::coop::SyncFrame(base), controller, t_view_caller, int(ao2::decouple::InExtraDraw()), int(native),
                 int(ao2::decouple::SlowCameraCadence()), int(scoped), fov, alpha, yaw_in, LoadF32(base, rotation + 4),
                 pitch_in, LoadF32(base, rotation), LoadF32(base, location), LoadF32(base, location + 4),
                 LoadF32(base, location + 8), orbit);
    std::fflush(f);
  }

  PlayerViews &Views(uint32_t player, uint32_t controller)
  {
    for (PlayerViews &p : g_players)
    {
      if (p.player == player && p.caller == t_view_caller)
      {
        // A scene view can reuse its LocalPlayer after its controller changes.
        if (p.controller != controller)
        {
          p = PlayerViews{};
          p.player = player;
          p.caller = t_view_caller;
          p.controller = controller;
        }
        return p;
      }
    }
    for (PlayerViews &p : g_players)
    {
      if (!p.player)
      {
        p.player = player;
        p.caller = t_view_caller;
        p.controller = controller;
        return p;
      }
    }
    g_players[0] = PlayerViews{};
    g_players[0].player = player;
    g_players[0].caller = t_view_caller;
    g_players[0].controller = controller;
    return g_players[0];
  }

  // Notes a new step when the world has ticked since the last view.
  void NextStep(PlayerViews &p)
  {
    uint32_t step = ao2::decouple::WorldStep();
    if (p.step == step)
    {
      return;
    }
    p.missed = p.step + 1 != step;
    p.step = step;
    p.new_step = true;
  }

  // Rotator difference by the shorter way round.
  float Turn(float from, float to)
  {
    float d = std::fmod(to - from, 65536.0f);
    if (d > 32768.0f)
    {
      d -= 65536.0f;
    }
    else if (d < -32768.0f)
    {
      d += 65536.0f;
    }
    return d;
  }

  // Places the view (location, rotation, field of view) between the last
  // two changes' in place, `fraction` of the way; false when it is the
  // step's own (a cut).
  bool Interpolate(uint8_t *base, uint32_t controller, uint32_t location, uint32_t rotation, double &fov,
                   float &fraction, bool scoped)
  {
    PlayerViews &p = Views(t_view_player, controller);
    NextStep(p);
    if (p.new_step || (p.cur.has && p.cur.scoped != scoped))
    {
      p.new_step = false;
      View v;
      for (int i = 0; i < 3; i++)
      {
        v.location[i] = LoadF32(base, location + 4 * i);
        v.rotation[i] = LoadF32(base, rotation + 4 * i);
      }
      v.fov = float(fov);
      v.has = true;
      v.scoped = scoped;
      v.pawn = controller ? LoadU32(base, controller + kControllerPawn) : 0;
      for (int i = 0; v.pawn && i < 3; i++)
      {
        v.pawn_location[i] = LoadF32(base, v.pawn + kActorLocation + 4 * i);
      }
      bool same = p.cur.has && std::memcmp(v.location, p.cur.location, sizeof v.location) == 0 &&
                  std::memcmp(v.rotation, p.cur.rotation, sizeof v.rotation) == 0 && v.fov == p.cur.fov &&
                  v.pawn == p.cur.pawn && v.scoped == p.cur.scoped;
      if (same && !p.missed && p.step - p.cur_step < kMaxGap)
      {
        // Not moved on this step: the last change goes on.
        p.cur = v;
      }
      else
      {
        // A camera that stood still longer was at cur on the step before.
        uint32_t gap = p.step - p.cur_step;
        const bool lens_cut = scoped && std::max(v.fov, p.cur.fov) > 1.25f * std::min(v.fov, p.cur.fov);
        p.cut = p.missed || !p.cur.has || p.cur.scoped != scoped || p.cur.pawn != v.pawn || lens_cut;
        p.gap = gap && gap <= kMaxGap ? gap : 1;
        p.prev = p.cur;
        p.cur = v;
        p.cur_step = p.step;
      }
      if (!p.cut && p.prev.has && p.cur_step == p.step)
      {
        float move = 0, turn = 0;
        for (int i = 0; i < 3; i++)
        {
          float d = p.cur.location[i] - p.prev.location[i];
          move += d * d;
          turn = std::max(turn, std::fabs(Turn(p.prev.rotation[i], p.cur.rotation[i])));
        }
        p.cut = std::sqrt(move) > kMaxMove || turn > kMaxTurn;
      }
    }
    if (p.cut || !p.prev.has)
    {
      return false;
    }
    float a = std::min((float(p.step - p.cur_step) + float(ao2::decouple::Alpha())) / float(p.gap), 1.0f);
    fraction = a;
    for (int i = 0; i < 3; i++)
    {
      StoreF32(base, location + 4 * i, p.prev.location[i] + (p.cur.location[i] - p.prev.location[i]) * a);
      StoreF32(base, rotation + 4 * i, p.prev.rotation[i] + Turn(p.prev.rotation[i], p.cur.rotation[i]) * a);
    }
    if (!scoped && std::fabs(p.cur.fov - p.prev.fov) <= kMaxFovChange)
    {
      fov = p.prev.fov + (p.cur.fov - p.prev.fov) * a;
    }
    return true;
  }

  // The unit axes of a rotator (the rows of UE3's FRotationMatrix).
  void Axes(const float rotation[3], float axes[3][3])
  {
    constexpr double kRad = 3.14159265358979323846 / 32768.0;
    double sp = std::sin(rotation[0] * kRad), cp = std::cos(rotation[0] * kRad);
    double sy = std::sin(rotation[1] * kRad), cy = std::cos(rotation[1] * kRad);
    double sr = std::sin(rotation[2] * kRad), cr = std::cos(rotation[2] * kRad);
    double m[3][3] = {{cp * cy, cp * sy, sp},
                      {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp},
                      {-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp}};
    for (int i = 0; i < 3; i++)
    {
      for (int j = 0; j < 3; j++)
      {
        axes[i][j] = float(m[i][j]);
      }
    }
  }

  // Adds the predicted mouse turn to the drawn view; `alpha` >= 0: the view
  // is between the last two steps, that far. Returns the orbit radius used
  // (-1: none).
  float Predict(uint8_t *base, uint32_t controller, uint32_t location, uint32_t rotation, float alpha,
                float predict_pitch, float predict_yaw, double fov)
  {
    float old_rotation[3], new_rotation[3], drawn[3];
    for (int i = 0; i < 3; i++)
    {
      old_rotation[i] = LoadF32(base, rotation + 4 * i);
      drawn[i] = LoadF32(base, location + 4 * i);
    }
    new_rotation[0] = old_rotation[0] + predict_pitch;
    new_rotation[1] = old_rotation[1] + predict_yaw;
    new_rotation[2] = old_rotation[2];
    for (int i = 0; i < 2; i++)
    {
      StoreF32(base, rotation + 4 * i, new_rotation[i]);
    }
    uint32_t pawn = REXCVAR_GET(ao2_predict_camera_orbit) ? LoadU32(base, controller + kControllerPawn) : 0;
    if (!pawn)
    {
      return -1.0f;
    }
    // A scoped view turns about the eye. Orbiting it around the pawn also
    // translates the image, which is especially visible at high magnification.
    // Fade the translation while the game zooms between the two views.
    constexpr double kScopedFov = 25.0, kShoulderFov = 45.0;
    const float orbit_weight = float(std::clamp((fov - kScopedFov) / (kShoulderFov - kScopedFov), 0.0, 1.0));
    if (!(orbit_weight > 0.0f))
    {
      return -1.0f;
    }
    // The pawn as drawn: between its places on the last two steps.
    float pivot[3];
    for (int i = 0; i < 3; i++)
    {
      pivot[i] = LoadF32(base, pawn + kActorLocation + 4 * i);
    }
    if (alpha >= 0.0f)
    {
      const PlayerViews &p = Views(t_view_player, controller);
      if (p.prev.pawn == pawn && p.cur.pawn == pawn)
      {
        for (int i = 0; i < 3; i++)
        {
          pivot[i] = p.prev.pawn_location[i] + (p.cur.pawn_location[i] - p.prev.pawn_location[i]) * alpha;
        }
      }
    }
    float offset[3], radius2 = 0.0f;
    for (int i = 0; i < 3; i++)
    {
      offset[i] = drawn[i] - pivot[i];
      radius2 += offset[i] * offset[i];
    }
    float radius = std::sqrt(radius2);
    if (!(radius > 1.0f && radius < kMaxOrbitRadius))
    {
      return -1.0f;
    }
    float from[3][3], to[3][3];
    Axes(old_rotation, from);
    Axes(new_rotation, to);
    for (int i = 0; i < 3; i++)
    {
      float turned = 0.0f;
      for (int axis = 0; axis < 3; axis++)
      {
        float local = offset[0] * from[axis][0] + offset[1] * from[axis][1] + offset[2] * from[axis][2];
        turned += local * to[axis][i];
      }
      StoreF32(base, location + 4 * i, drawn[i] + (turned - offset[i]) * orbit_weight);
    }
    return radius;
  }
  // The view's field of view (degrees) widened by ao2_fov: the on-foot 70
  // becomes ao2_fov, every other one (aiming, vehicles) is scaled alike in
  // tangent space, so a zoom keeps its magnification relative to the camera.
  // Not in cinematic mode (the controller's bCinematicMode, +544 0x80): the
  // scenes are framed for their own lens.
  constexpr double kGameFov = 70.0;
  constexpr uint32_t kCinematicFlags = 544, kCinematicMode = 0x80;
  std::atomic<float> g_scene_fov{70.0f};
  std::atomic<bool> g_scope_trace_active{false};

  struct ScopeSample
  {
    float location[3];
    float rotation[3];
  };

  ScopeSample ReadScopeSample(const uint8_t *base, uint32_t location, uint32_t rotation)
  {
    return {{LoadF32(base, location), LoadF32(base, location + 4), LoadF32(base, location + 8)},
            {LoadF32(base, rotation), LoadF32(base, rotation + 4), LoadF32(base, rotation + 8)}};
  }

  void TraceScope(const uint8_t *base, uint32_t step, double alpha, float fraction, double fov,
                  const ScopeSample &raw, const ScopeSample &drawn, uint32_t view_width, uint32_t view_height,
                  FILE *log)
  {
    LARGE_INTEGER ticks, frequency;
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&frequency);
    std::fprintf(log,
                 "%.3f step=%u sync=%u extra=%d alpha=%.3f mix=%.3f fov=%.4f rect=%ux%u unconstrained=%d "
                 "raw_pos=%.4f,%.4f,%.4f raw_rot=%.3f,%.3f,%.3f "
                 "draw_pos=%.4f,%.4f,%.4f draw_rot=%.3f,%.3f,%.3f\n",
                 1000.0 * double(ticks.QuadPart) / double(frequency.QuadPart), step, ao2::coop::SyncFrame(base),
                 int(ao2::decouple::InExtraDraw()), alpha, fraction, fov, view_width, view_height,
                 int(t_unconstrained_scope),
                 raw.location[0], raw.location[1], raw.location[2], raw.rotation[0], raw.rotation[1], raw.rotation[2],
                 drawn.location[0], drawn.location[1], drawn.location[2], drawn.rotation[0], drawn.rotation[1],
                 drawn.rotation[2]);
    static uint32_t samples = 0;
    if (++samples % 30 == 0)
    {
      std::fflush(log);
    }
  }

  bool UsingWeaponScope(PPCContext &ctx, uint8_t *base, uint32_t controller)
  {
    const uint32_t pawn = controller ? LoadU32(base, controller + kControllerPawn) : 0;
    if (!pawn)
    {
      return false;
    }
    static int32_t weapon_offset = -1;
    static uint32_t weapon_class = 0;
    if (weapon_offset < 0)
      weapon_offset = ao2::ue3::PropertyOffset(base, "Pawn", "Weapon");
    if (!weapon_class)
      weapon_class = ao2::ue3::FindClass(base, "AO2Weapon");
    const uint32_t weapon = weapon_offset >= 0 ? LoadU32(base, pawn + weapon_offset) : 0;
    // The native routine called by AO2Weapon.execIsUsingScope (TU3).
    constexpr uint32_t kIsUsingScope = 0x824B5EE8;
    return ao2::ue3::IsA(base, weapon, weapon_class) &&
           ao2::guest::Call(ctx, base, kIsUsingScope, ao2::guest::ScratchStack(ctx), weapon) != 0;
  }

  bool PlayerFillsFrame(const uint8_t *base, uint32_t player)
  {
    return player && LoadF32(base, player + kPlayerOrigin) == 0.0f &&
           LoadF32(base, player + kPlayerOrigin + 4) == 0.0f &&
           LoadF32(base, player + kPlayerSize) == 1.0f &&
           LoadF32(base, player + kPlayerSize + 4) == 1.0f;
  }

  double WidenFov(const uint8_t *base, uint32_t controller, double fov)
  {
    double want = std::clamp(REXCVAR_GET(ao2_fov), 50.0, 120.0);
    bool cinematic = controller && (LoadU32(base, controller + kCinematicFlags) & kCinematicMode);
    const double wide = std::max(1.0, double(ao2::aspect::GuestWidth()) * 9.0 /
                                         (double(ao2::aspect::GuestHeight()) * 16.0));
    if ((want != kGameFov || wide > 1.0) && !cinematic && fov > 1.0 && fov < 170.0)
    {
      constexpr double kHalfDegree = 3.14159265358979323846 / 360.0;
      double k = std::tan(want * kHalfDegree) / std::tan(kGameFov * kHalfDegree);
      fov = std::min(std::atan(std::tan(fov * kHalfDegree) * k * wide) / kHalfDegree, 170.0);
    }
    g_scene_fov.store(float(fov), std::memory_order_relaxed);
    return fov;
  }
} // namespace

namespace ao2::camera
{
  // MP CalcSceneView has already selected the camera FOV. Never read an
  // SP controller or SP cinematic flags from the other guest image.
  double VersusFov(double fov)
  {
    return WidenFov(nullptr, 0, fov);
  }

  float SceneFov()
  {
    return g_scene_fov.load(std::memory_order_relaxed);
  }

  bool ScopeTraceActive()
  {
    return g_scope_trace_active.load(std::memory_order_relaxed);
  }
} // namespace ao2::camera

void AO2ScopeProjectionHook(PPCRegister &constrained)
{
  if (t_unconstrained_scope || t_full_frame_cinematic)
    constrained.u64 = 0;
}

// ULocalPlayer::CalcSceneView: remember whose view is being made and where
// its location goes.
extern "C" REX_FUNC(__imp__sub_82BC9230);
extern "C" REX_FUNC(sub_82BC9230)
{
  uint32_t outer_player = t_view_player, outer_location = t_view_location;
  uint32_t outer_caller = t_view_caller;
  const bool outer_scope = t_unconstrained_scope;
  const bool outer_cinematic = t_full_frame_cinematic;
  t_view_player = ctx.r3.u32;
  t_view_location = ctx.r5.u32;
  t_view_caller = uint32_t(ctx.lr);
  t_unconstrained_scope = false;
  t_full_frame_cinematic = false;
  __imp__sub_82BC9230(ctx, base);
  t_view_player = outer_player;
  t_view_location = outer_location;
  t_view_caller = outer_caller;
  t_unconstrained_scope = outer_scope;
  t_full_frame_cinematic = outer_cinematic;
}

// The viewport client can add console scope margins after CalcSceneView.
// Only suppress those margins for the separate online projection, which
// renders at the local aspect while the world uses the console viewport.
extern "C" REX_FUNC(__imp__sub_824D6E98);
extern "C" REX_FUNC(sub_824D6E98)
{
  // r29 is the ULocalPlayer here. Use its normalized viewport so the
  // result is independent of the old pixel rect during a live resize.
  const bool full_scope = ctx.lr == 0x82BD5774 && PlayerFillsFrame(base, ctx.r29.u32) &&
                          9 * ao2::aspect::GuestWidth() != 16 * ao2::aspect::GuestHeight() &&
                          ao2::coop::InNetworkGame(base);
  __imp__sub_824D6E98(ctx, base);
  if (full_scope)
    ctx.r3.u64 = 0;
}

// The controller's field of view (r3 = controller) -> f1, degrees. Called by
// CalcSceneView right after GetPlayerViewPoint (see the top).
extern "C" REX_FUNC(__imp__sub_82902FC0);
extern "C" REX_FUNC(sub_82902FC0)
{
  uint32_t lr = uint32_t(ctx.lr);
  uint32_t stack = ctx.r1.u32;
  uint32_t controller = ctx.r3.u32;
  __imp__sub_82902FC0(ctx, base);
  if (lr != kAfterFov)
  {
    return;
  }
  if (!t_view_player || !t_view_location)
  {
    ctx.f1.f64 = WidenFov(base, controller, ctx.f1.f64);
    return;
  }
  // With one world update per slow frame, interleaving old camera samples
  // and predicted mouse turns can kick the image back as the input lands.
  const bool native_view = ao2::decouple::DrawingPausedWorld() || ao2::decouple::SlowCameraCadence();
  const bool cinematic = controller && (LoadU32(base, controller + kCinematicFlags) & kCinematicMode);
  // IsUsingScope stays true after releasing aim. The native FOV tells us
  // when the magnified lens is actually drawn during gameplay.
  const bool scoped = !cinematic && ctx.f1.f64 > 1.0 && ctx.f1.f64 < kMagnifiedScopeFov &&
                      UsingWeaponScope(ctx, base, controller);
  const bool main_view = t_view_caller == kMainSceneView;
  const uint32_t width = ao2::aspect::GuestWidth(), height = ao2::aspect::GuestHeight();
  const bool online_scope = main_view && scoped && ao2::coop::InNetworkGame(base);
  const bool full_frame = main_view && 9 * width != 16 * height && PlayerFillsFrame(base, t_view_player) &&
                          ctx.f31.f64 > 0.0 && ctx.f29.f64 > 0.0;
  const bool full_frame_scope = full_frame && online_scope;
  // The constrained camera path letterboxes using the console camera aspect.
  // Draw full-screen cinematics through the local viewport projection.
  t_full_frame_cinematic = full_frame && cinematic;
  t_unconstrained_scope = full_frame_scope;
  if (full_frame_scope || t_full_frame_cinematic)
  {
    // CalcSceneView builds the rectangle before the FOV call. In online play
    // that can still be the simulation extent.
    // The projection multiplies rectWidth / rectHeight by f24 / (f31 / f29).
    // Cancel that correction so a console aspect cannot survive in the lens.
    ao2::guest::StoreU32(base, stack + kViewWidth, width);
    ao2::guest::StoreU32(base, stack + kViewHeight, height);
    ctx.f24.f64 = float(ctx.f31.f64 / ctx.f29.f64);
  }
  if (full_frame_scope)
  {
    // Preserve the scope's vertical magnification.
    constexpr double kRadiansPerHalfDegree = std::numbers::pi / 360.0;
    const double aspect_scale = (9.0 * width) / (16.0 * height);
    ctx.f1.f64 = std::atan(std::tan(ctx.f1.f64 * kRadiansPerHalfDegree) * aspect_scale) / kRadiansPerHalfDegree;
  }
  FILE *scope_log = nullptr;
  if (main_view)
  {
    static int samples = 0;
    if (scoped && samples < REXCVAR_GET(ao2_scope_trace_frames))
    {
      static FILE *log = ao2::OpenLogFile("scope_view.log");
      scope_log = log;
      ++samples;
    }
    g_scope_trace_active.store(scope_log != nullptr, std::memory_order_relaxed);
  }
  const uint32_t location = t_view_location, rotation = stack + kViewRotation;
  const bool trace_view = main_view && TraceViewEnabled();
  const float yaw_in = trace_view ? LoadF32(base, rotation + 4) : 0.0f;
  const float pitch_in = trace_view ? LoadF32(base, rotation) : 0.0f;
  if (native_view)
  {
    // Start a new interpolation history when the normal camera takes over.
    PlayerViews &history = Views(t_view_player, controller);
    history.cur.has = false;
    history.prev.has = false;
    history.new_step = true;
    if (scoped)
    {
      // Keep the scope's native view and lens together with its reticle.
      g_scene_fov.store(float(ctx.f1.f64), std::memory_order_relaxed);
    }
    else
    {
      ctx.f1.f64 = WidenFov(base, controller, ctx.f1.f64);
    }
    if (scope_log)
    {
      const auto sample = ReadScopeSample(base, location, rotation);
      TraceScope(base, ao2::decouple::WorldStep(), -1.0, 0.0f, ctx.f1.f64, sample, sample,
                 LoadU32(base, stack + kViewWidth), LoadU32(base, stack + kViewHeight), scope_log);
    }
    if (trace_view)
    {
      DebugView(base, controller, location, rotation, yaw_in, pitch_in, -1.0, true, -1.0f, scoped, ctx.f1.f64);
    }
    return;
  }
  ScopeSample raw_scope{};
  if (scope_log)
  {
    raw_scope = ReadScopeSample(base, location, rotation);
  }
  double fov = ctx.f1.f64;
  float fraction = 1.0f;
  bool interpolate = REXCVAR_GET(ao2_interp_camera) && ao2::decouple::Active();
  bool interpolated = interpolate && Interpolate(base, controller, location, rotation, fov, fraction, scoped);
  uint32_t step = ao2::decouple::WorldStep();
  double alpha = ao2::decouple::Alpha();
  float predict_pitch = 0.0f, predict_yaw = 0.0f, orbit = -1.0f;
  if (!cinematic && !scoped && ao2::mouse::PredictedTurn(base, controller, step, fraction, predict_pitch, predict_yaw))
  {
    orbit = Predict(base, controller, location, rotation, interpolated ? fraction : -1.0f, predict_pitch,
                    predict_yaw, fov);
  }
  if (scoped)
  {
    g_scene_fov.store(float(fov), std::memory_order_relaxed);
    if (scope_log)
    {
      TraceScope(base, step, alpha, fraction, fov, raw_scope, ReadScopeSample(base, location, rotation),
                 LoadU32(base, stack + kViewWidth), LoadU32(base, stack + kViewHeight), scope_log);
    }
  }
  else
  {
    ctx.f1.f64 = WidenFov(base, controller, fov);
  }
  if (trace_view)
  {
    DebugView(base, controller, location, rotation, yaw_in, pitch_in, interpolated ? fraction : -1.0, false, orbit,
              scoped, ctx.f1.f64);
  }
}
