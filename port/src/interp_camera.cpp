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
// places on the last two steps like everything else.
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

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "decouple.h"
#include "log_files.h"
#include "mouse_aim.h"

REXCVAR_DEFINE_BOOL(ao2_interp_camera, true, "Gameplay",
                    "With ao2_decouple: draw the camera between simulation steps (smooth at any frame rate, "
                    "one step behind)");
REXCVAR_DEFINE_BOOL(ao2_predict_camera_orbit, true, "Input",
                    "With ao2_predict_camera: turn the camera location around the character with the predicted "
                    "turn (as the third-person camera orbits it)");
REXCVAR_DEFINE_INT32(ao2_interp_debug, 0, "Debug",
                     "Log this many interpolated views (step, alpha, yaw in and out) to interp.log");

REXCVAR_DEFINE_DOUBLE(ao2_fov, 70.0, "Gameplay",
                      "Field of view of the on-foot camera in degrees (horizontal; 70 = the game's). Aiming and "
                      "the other cameras are widened alike, the scenes keep theirs")
    .range(50.0, 120.0);

namespace
{
  constexpr uint32_t kAfterFov = 0x82BC94CC;   // return address of CalcSceneView's field of view call
  constexpr uint32_t kViewRotation = 256;      // CalcSceneView's float rotation, from its stack pointer

  // Farther than this between two steps: a cut, not a move.
  constexpr float kMaxMove = 1500.0f;         // world units
  constexpr uint32_t kMaxGap = 4;             // steps between the changes of a moving view
  constexpr float kMaxTurn = 65536.0f / 6.0f; // rotator units (60 degrees)
  constexpr float kMaxFovChange = 40.0f;      // degrees
  constexpr float kMaxOrbitRadius = 1500.0f;  // world units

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
    uint32_t pawn = 0;
    float pawn_location[3] = {};
  };

  // The views of one local player at its last two changes.
  struct PlayerViews
  {
    uint32_t player = 0;
    uint32_t step = 0;     // the last step a view was made on
    bool new_step = false; // its first view is not looked at yet
    bool missed = true;    // steps without a view before it
    uint32_t cur_step = 0; // the step cur was made on
    uint32_t gap = 1;      // steps from prev to cur
    View prev, cur;
    bool cut = true; // prev is no use (first step, or a jump)
  };
  PlayerViews g_players[4];

  // The local player and the location CalcSceneView is making (game thread).
  thread_local uint32_t t_view_player = 0;
  thread_local uint32_t t_view_location = 0;

  FILE *InterpLog()
  {
    static FILE *f = ao2::OpenLogFile("interp.log");
    return f;
  }

  void DebugView(uint32_t step, double alpha, float yaw_in, float yaw_out, bool cut, float predict_yaw,
                 float predict_pitch, float orbit)
  {
    static int left = -1;
    if (left < 0)
    {
      left = REXCVAR_GET(ao2_interp_debug);
    }
    if (left <= 0)
    {
      return;
    }
    FILE *f = InterpLog();
    if (!f)
    {
      return;
    }
    LARGE_INTEGER t, freq;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&freq);
    std::fprintf(f, "%.3f step %u alpha %.3f yaw %.1f -> %.1f%s predict yaw %.1f pitch %.1f orbit %.0f\n",
                 double(t.QuadPart) * 1000.0 / double(freq.QuadPart), step, alpha, yaw_in, yaw_out, cut ? " cut" : "",
                 predict_yaw, predict_pitch, orbit);
    if (--left % 256 == 0)
    {
      std::fflush(f);
    }
  }

  PlayerViews &Views(uint32_t player)
  {
    for (PlayerViews &p : g_players)
    {
      if (p.player == player)
      {
        return p;
      }
    }
    for (PlayerViews &p : g_players)
    {
      if (!p.player)
      {
        p.player = player;
        return p;
      }
    }
    g_players[0] = PlayerViews{};
    g_players[0].player = player;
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
                   float &fraction)
  {
    PlayerViews &p = Views(t_view_player);
    NextStep(p);
    if (p.new_step)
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
      v.pawn = controller ? LoadU32(base, controller + kControllerPawn) : 0;
      for (int i = 0; v.pawn && i < 3; i++)
      {
        v.pawn_location[i] = LoadF32(base, v.pawn + kActorLocation + 4 * i);
      }
      bool same = p.cur.has && std::memcmp(v.location, p.cur.location, sizeof v.location) == 0 &&
                  std::memcmp(v.rotation, p.cur.rotation, sizeof v.rotation) == 0 && v.fov == p.cur.fov &&
                  v.pawn == p.cur.pawn;
      if (same && !p.missed && p.step - p.cur_step < kMaxGap)
      {
        // Not moved on this step: the last change goes on.
        p.cur = v;
      }
      else
      {
        // A camera that stood still longer was at cur on the step before.
        uint32_t gap = p.step - p.cur_step;
        p.cut = p.missed || !p.cur.has;
        p.gap = gap <= kMaxGap ? gap : 1;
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
    if (std::fabs(p.cur.fov - p.prev.fov) <= kMaxFovChange)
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
                float predict_pitch, float predict_yaw)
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
    // The pawn as drawn: between its places on the last two steps.
    float pivot[3];
    for (int i = 0; i < 3; i++)
    {
      pivot[i] = LoadF32(base, pawn + kActorLocation + 4 * i);
    }
    if (alpha >= 0.0f)
    {
      const PlayerViews &p = Views(t_view_player);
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
      StoreF32(base, location + 4 * i, drawn[i] - offset[i] + turned);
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
  float SceneFov()
  {
    return g_scene_fov.load(std::memory_order_relaxed);
  }
} // namespace ao2::camera

// ULocalPlayer::CalcSceneView: remember whose view is being made and where
// its location goes.
extern "C" REX_FUNC(__imp__sub_82BC9230);
extern "C" REX_FUNC(sub_82BC9230)
{
  uint32_t outer_player = t_view_player, outer_location = t_view_location;
  t_view_player = ctx.r3.u32;
  t_view_location = ctx.r5.u32;
  __imp__sub_82BC9230(ctx, base);
  t_view_player = outer_player;
  t_view_location = outer_location;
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
  if (!t_view_player || !t_view_location || !REXCVAR_GET(ao2_interp_camera) || !ao2::decouple::Active())
  {
    ctx.f1.f64 = WidenFov(base, controller, ctx.f1.f64);
    return;
  }
  uint32_t location = t_view_location, rotation = stack + kViewRotation;
  float yaw_in = LoadF32(base, rotation + 4);
  double fov = ctx.f1.f64;
  float fraction = 1.0f;
  bool interpolated = Interpolate(base, controller, location, rotation, fov, fraction);
  ctx.f1.f64 = fov;
  float yaw_out = LoadF32(base, rotation + 4);
  uint32_t step = ao2::decouple::WorldStep();
  double alpha = ao2::decouple::Alpha();
  float predict_pitch = 0.0f, predict_yaw = 0.0f, orbit = -1.0f;
  if (ao2::mouse::PredictedTurn(base, controller, step, alpha, interpolated, predict_pitch, predict_yaw))
  {
    orbit = Predict(base, controller, location, rotation, interpolated ? fraction : -1.0f, predict_pitch,
                    predict_yaw);
  }
  DebugView(step, interpolated ? alpha : -1.0, yaw_in, yaw_out, !interpolated, predict_yaw, predict_pitch, orbit);
  ctx.f1.f64 = WidenFov(base, controller, ctx.f1.f64);
}
