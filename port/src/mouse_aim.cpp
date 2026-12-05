// mouse_aim.cpp - Native mouse aiming (the first game's port's approach).
//
// The SDK's keyboard/mouse driver captures the cursor (mnk_mouse) but does not
// turn the mouse into the right stick (mnk_mouse_to_stick = false): the stick is
// a turn rate with a dead zone, acceleration and a speed cap, while the mouse
// is a displacement. Instead the mouse turns the camera directly.
//
// The game turns the on-foot camera in sub_82467AC0, the native behind
// AO2PlayerController.UpdateLookingAction (exec thunk sub_82549D40; r3 =
// controller, f1 = delta time - the first game's sub_82364CA0). It reads the
// look rotation from [controller+2444]+4636 (float FRotator: pitch, yaw,
// roll; 65536 = full turn), adds the per-frame turn of the right stick after
// the aiming graph and sets the result. The mouse is added to that rotation
// right before the call, so it skips the stick's velocity shaping but still
// goes through the game's own limits and look-at overrides.
//
// Where that function doesn't run for the player (vehicles, turrets, menus,
// cutscenes) the mouse falls back to the right stick, merged in the
// XInputGetState hook (input_script.cpp).
//
// Online co-op is a lockstep simulation (coop.h): a rotation written on one
// machine only would desync the game. There the mouse travels with the pad
// input, as in the first game's port: right after the viewport's pad poll
// (sub_82CFCD78, action_keys.cpp) the turn of this lockstep frame - already in
// rotation units, with this player's sensitivity and zoom - goes into the
// gameplay viewport's InputAxis (sub_82BB3B38) as the keys MouseX / MouseY,
// which the frame record stores like the sticks (key table 0x83723310 entries
// 19 / 20, int(value * 127)). The frame's replay (sub_82C6FF88) on both
// machines hands the turn to UpdateLookingAction of that record's player on
// the same frame, so both add the same rotation.
//
// Local camera prediction (ao2_predict_camera, PredictedTurn below): the
// drawn view gets this player's mouse turn that the simulation has not
// applied yet - movement not taken yet, and online the turns sent but not
// replayed (the input delay) - so the picture follows the mouse at once.
// Only the drawn view changes (interp_camera.cpp); the simulation catches up
// by itself.
#include "mouse_aim.h"

#include "action_keys.h"
#include "coop.h"
#include "cutscene_skip.h"
#include "decouple.h"
#include "guest_call.h"
#include "log_files.h"
#include "menu_mouse.h"
#include "recoil.h"
#include "ue3_reflect.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include <rex/cvar.h>
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>

REXCVAR_DEFINE_BOOL(ao2_mouse_aim, true, "Input",
                    "Native mouse aiming: the mouse turns the camera directly instead of through the right "
                    "stick (needs mnk_mode, mnk_mouse; mnk_mouse_to_stick = false)");
REXCVAR_DEFINE_DOUBLE(ao2_mouse_sensitivity, 2.0, "Input",
                      "Mouse aiming sensitivity: camera turn per mouse count = 0.022 deg x this (as in Source "
                      "games)")
    .range(0.01, 100.0);
REXCVAR_DEFINE_DOUBLE(ao2_mouse_zoom_sensitivity, 1.0, "Input",
                      "Extra mouse sensitivity factor while zoomed in (precision aiming mode); the turn is "
                      "already scaled to the FOV")
    .range(0.05, 10.0);
REXCVAR_DEFINE_BOOL(ao2_mouse_dash_smooth, true, "Input",
                    "Sprinting: the mouse moves the camera within the sprint's 5 deg window either way of the run "
                    "and the camera eases there, instead of jumping across the window");
REXCVAR_DEFINE_BOOL(ao2_mouse_invert_y, false, "Input", "Invert mouse Y");
REXCVAR_DEFINE_DOUBLE(ao2_mouse_stick_sensitivity, 1.0, "Input",
                      "Mouse sensitivity where it drives the right stick (turrets, vehicles, menus): full stick "
                      "speed at 1500 mouse counts per second / this")
    .range(0.01, 10.0);
REXCVAR_DEFINE_BOOL(ao2_predict_camera, true, "Input",
                    "The drawn camera turns with the mouse at once, before the simulation (online: "
                    "before the partner's machine) has applied the turn");
REXCVAR_DEFINE_BOOL(ao2_mouse_debug, false, "Debug", "Log native mouse aiming to mouse_aim.log");

namespace
{
  using clock = std::chrono::steady_clock;

  // Native aiming counts as idle after this long without a camera update.
  constexpr auto kNativeIdle = std::chrono::milliseconds(250);
  // Movement nobody took for this long (loading screens) is dropped instead of
  // landing as one jump afterwards.
  constexpr auto kStaleDelta = std::chrono::milliseconds(250);
  constexpr double kRotationUnitsPerDegree = 65536.0 / 360.0;
  constexpr double kDegreesPerCount = 0.022;
  // A larger pitch step per frame could wrap past +-180 deg and land on the
  // wrong limit.
  constexpr float kMaxPitchStep = 8192.0f;

  // The look state published to the render thread. The game thread writes
  // everything but blend/blend_at; PredictedTurn (render thread) advances the
  // blend. One lock keeps the snapshot whole.
  struct PredictState
  {
    uint32_t controller = 0;
    bool live = false;       // the game takes the mouse's turn now
    bool hard_off = false;   // cinematic / matinee / another camera: no fade
    bool dashing = false;
    bool aiming = false;
    bool accepted = true;    // the last measured turn was kept
    bool cam_ok = true;      // the camera follows the look
    bool matinee = false;
    bool cinematic = false;
    float blend = 0.0f;
    clock::time_point blend_at;
    float debt_yaw = 0.0f;   // accepted, not drawn yet (rotation units)
    float debt_pitch = 0.0f;
    float limit_bottom = -9102.0f;
    float limit_top = 6498.0f;
    float dash_lo = -910.0f;
    float dash_hi = 910.0f;
    uint32_t applied_step = ~0u;
    uint32_t applied_controller = 0;
    float applied_yaw = 0.0f;
    float applied_pitch = 0.0f;
    clock::time_point live_at;
    float cam_off = 0.0f;
    uint32_t view_target = 0;
    bool view_target_bad = false;
  };

  // AO2PlayerController: the character whose look rotation the camera
  // follows, and the rotation in it.
  constexpr uint32_t kHolder = 2444;
  constexpr uint32_t kLookRotation = 4636;
  // Controller.Pawn.
  constexpr uint32_t kPawn = 528;
  // Actor.Rotation (ints: pitch, yaw, roll).
  constexpr uint32_t kPawnRotation = 252;
  // PlayerController.PlayerCamera, and in it Camera.CameraCache.POV.FOV
  // (CameraCache at 636: TimeStamp, then the POV: location, rotation, FOV).
  constexpr uint32_t kPlayerCamera = 876;
  constexpr uint32_t kCameraFov = 664;
  constexpr uint32_t kCameraRotation = 652; // the POV's rotation (pitch, yaw, roll as floats)
  // On-foot camera FOV, the one ao2_mouse_sensitivity is set for.
  constexpr double kBaseFov = 70.0;

  std::mutex g_mutex;
  float g_dx = 0.0f; // Mouse counts not applied yet.
  float g_dy = 0.0f;
  clock::time_point g_last_take;
  std::atomic<int64_t> g_native_seen{0}; // clock ticks of the last camera update
  std::atomic<int64_t> g_player_seen{0}; // ... of the last look update of the player with the keyboard

  // Prediction state (see PredictState). `g_predict` is guarded by g_mutex,
  // the same lock as g_dx/g_dy: the render thread reads a whole snapshot.
  PredictState g_predict;

  // The game stops updating the look; prediction is stale after this.
  constexpr auto kLiveTimeout = std::chrono::milliseconds(200);
  // The predicted turn fades in/out over this long (seconds).
  constexpr double kPredictEase = 0.08;
  // A camera this far from the look (rotation units, 22.5 deg) is not the
  // player's camera; it must stay there two steps to turn the prediction off.
  constexpr float kMaxCameraOff = 4096.0f;
  // A turn smaller than this (rotation units) proves nothing about the game.
  constexpr float kAcceptMin = 32.0f;
  // The game keeps at least this part of the asked turn: a clamp or a scale
  // is still "taken"; a hold (cutscene) leaves almost nothing.
  constexpr float kAcceptFraction = 0.25f;
  // The controller's cinematic flag (interp_camera.cpp uses the same).
  constexpr uint32_t kCinematicFlags = 544, kCinematicMode = 0x80;
  // The sprint camera may lead the body by the window plus this (the body
  // follows the look by about 128 units a step).
  constexpr float kDashSlack = 128.0f;

  rex::ui::Window *g_window = nullptr;

  bool NativeActive()
  {
    auto seen = clock::time_point(clock::duration(g_native_seen.load(std::memory_order_relaxed)));
    return REXCVAR_GET(ao2_mouse_aim) && clock::now() - seen < kNativeIdle;
  }

  void TakeDelta(float &dx, float &dy)
  {
    std::lock_guard lock(g_mutex);
    dx = g_dx;
    dy = g_dy;
    g_dx = 0.0f;
    g_dy = 0.0f;
    g_last_take = clock::now();
  }

  class MouseListener : public rex::ui::WindowInputListener
  {
  public:
    void OnMouseMove(rex::ui::MouseEvent &e) override
    {
      // Only while the SDK driver holds the cursor (hidden, relative mode).
      if (!g_window || !g_window->HasFocus() ||
          g_window->GetCursorVisibility() != rex::ui::Window::CursorVisibility::kHidden)
      {
        return;
      }
      ao2::mouse::InjectDelta(e.dx(), e.dy());
    }
  };

  MouseListener g_listener;

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(f));
  }

  FILE *DebugLog()
  {
    static FILE *f = ao2::OpenLogFile("mouse_aim.log");
    return f;
  }

  // FOV of the player's camera in degrees, 0 when there is no camera.
  float CameraFov(const uint8_t *base, uint32_t controller)
  {
    uint32_t camera = ao2::guest::LoadU32(base, controller + kPlayerCamera);
    if (camera < 0x40000000 || camera >= 0x80000000 || (camera & 3))
    {
      return 0.0f;
    }
    return LoadF32(base, camera + kCameraFov);
  }

  // Mouse sensitivity factor for the current zoom: the picture moves under
  // the mouse at the same rate at the screen center whatever the FOV.
  double ZoomScale(float fov, bool aiming)
  {
    if (!(fov > 1.0f && fov < 170.0f))
    {
      return 1.0;
    }
    constexpr double kHalfDegree = 3.14159265358979323846 / 360.0;
    double scale = std::tan(fov * kHalfDegree) / std::tan(kBaseFov * kHalfDegree);
    if (aiming)
    {
      scale *= REXCVAR_GET(ao2_mouse_zoom_sensitivity);
    }
    return scale;
  }

  // ---------------------------------------------------------------------
  // Mouse through the lockstep input (online co-op)
  // ---------------------------------------------------------------------

  // FName globals of the MouseX / MouseY keys (set at startup).
  constexpr uint32_t kNameMouseX = 0x837B8B74;
  constexpr uint32_t kNameMouseY = 0x837B8908;
  // Their entries in the frame record's key table (0x83723310).
  constexpr uint32_t kKeyMouseX = 19, kKeyMouseY = 20;
  // The gameplay viewport's InputAxis (r3 = [viewport + 52], r4 = viewport,
  // r5 = pad, r6 = key, f1 = value, f2 = time): records into the lockstep
  // frame.
  constexpr uint32_t kGameplayInputAxis = 0x82BB3B38;
  constexpr uint32_t kFrameSync = 0x837BD7CC;     // frame sync object singleton
  constexpr uint32_t kSyncIsNetwork = 0x82C6F930; // (sync) -> network game
  constexpr uint32_t kPlasma = 0x837BD7E0;        // Plasma manager (coop.h)

  // The record sends axes to the partner as signed bytes, so a frame's turn
  // travels as a byte code: steps of one rotation unit up to 32, then 5 %
  // larger per code up to ~18 deg per frame. What a code cannot represent is
  // carried into the next frame, so the sum stays exact. Both machines decode
  // with the same integer table.
  constexpr int kTurnCodeMax = 127;

  const std::array<int32_t, kTurnCodeMax + 1> &TurnTable()
  {
    static const auto table = [] {
      std::array<int32_t, kTurnCodeMax + 1> t{};
      for (int c = 0; c <= kTurnCodeMax; ++c)
      {
        int32_t v = c <= 32 ? c : int32_t(std::lround(32.0 * std::pow(1.05, c - 32)));
        t[c] = c > 0 ? std::max(v, t[c - 1] + 1) : 0;
      }
      return t;
    }();
    return table;
  }

  double DecodeTurn(int code)
  {
    code = std::clamp(code, -kTurnCodeMax, kTurnCodeMax);
    double v = TurnTable()[std::abs(code)];
    return code < 0 ? -v : v;
  }

  // The code whose turn is nearest to `units` (rotation units).
  int EncodeTurn(double units)
  {
    const auto &t = TurnTable();
    double a = std::fabs(units);
    int best = 0;
    for (int c = 1; c <= kTurnCodeMax; ++c)
    {
      if (std::fabs(t[c] - a) < std::fabs(t[best] - a))
      {
        best = c;
      }
    }
    return units < 0 ? -best : best;
  }

  uint64_t LoadName(const uint8_t *base, uint32_t addr)
  {
    return uint64_t(ao2::guest::LoadU32(base, addr)) << 32 | ao2::guest::LoadU32(base, addr + 4);
  }

  // The PlayerController of a controller id: GEngine's local players (+820,
  // count +824), LocalPlayer +96 = ControllerId (as sub_82BB3AE0 finds it).
  uint32_t ControllerOf(const uint8_t *base, uint32_t controller_id)
  {
    using ao2::guest::LoadU32;
    uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    int32_t count = players ? std::min(int32_t(LoadU32(base, engine + 824)), 4) : 0;
    for (int32_t i = 0; i < count; ++i)
    {
      uint32_t player = LoadU32(base, players + i * 4);
      if (player && LoadU32(base, player + 96) == controller_id)
      {
        return LoadU32(base, player + 64);
      }
    }
    return 0;
  }

  // This machine's player in a network game. Both players have a local
  // player and a controller on both machines, numbered by the network, so
  // the first local player can be the partner's. The Plasma manager's roster
  // (+5904; entries at +8 and +12: pad, network controller id) gives the id
  // of this machine's pad, as the gameplay InputAxis translates it
  // (sub_82C5D000).
  uint32_t LockstepController(const uint8_t *base)
  {
    using ao2::guest::LoadU32;
    uint32_t pad = ao2::mouse::KeyboardUser();
    uint32_t plasma = LoadU32(base, kPlasma);
    uint32_t roster = plasma ? LoadU32(base, plasma + 5904) : 0;
    for (uint32_t i = 0; roster && i < 2; ++i)
    {
      uint32_t entry = LoadU32(base, roster + 8 + i * 4);
      if (entry && LoadU32(base, entry) == pad)
      {
        return ControllerOf(base, LoadU32(base, entry + 4));
      }
    }
    return 0;
  }

  // Only the player with the keyboard turns with the mouse: the first local
  // player's controller (split-screen gives the keyboard to player 1), online
  // the controller of this machine's player.
  bool TakesMouse(const uint8_t *base, uint32_t controller)
  {
    if (ao2::coop::InNetworkGame(base))
    {
      return controller && controller == LockstepController(base);
    }
    // Split-screen: the keyboard may be player 2's, whose local player has
    // ControllerId 1 (split_join.cpp's SetControllerId); without this their
    // mouse fell back to the right stick, a much slower turn.
    uint32_t keyboard = ao2::mouse::KeyboardUser();
    if (keyboard == 0)
    {
      return controller == ao2::guest::LocalController(base);
    }
    return keyboard < 4 && controller && controller == ControllerOf(base, keyboard);
  }

  // Sender (game thread): turn of the current lockstep frame (rotation units).
  uint32_t g_send_frame = ~0u;
  double g_send_yaw = 0.0, g_send_pitch = 0.0; // this frame + carry
  int g_sent_yaw = 0, g_sent_pitch = 0;        // codes the record holds
  std::atomic<uint32_t> g_local_controller{0}; // this machine's player on foot
  std::atomic<std::thread::id> g_game_thread{};

  // Receiver: turn replayed for a controller (game thread only). `frame` is
  // the record's lockstep frame (record +52), `sync` the sync frame it is
  // applied in (the game may hand a finished record over a frame later).
  struct PendingTurn
  {
    uint32_t frame = 0;
    uint32_t sync = 0;
    int yaw = 0, pitch = 0; // turn codes
  };
  std::map<uint32_t, PendingTurn> g_pending;

  // Prediction (game thread). Turns this machine's player sent (codes of
  // finished lockstep frames) that the replay has not applied yet, oldest
  // first; lost ones age out. The frame number is the identity: a replay of
  // frame F is done with everything sent up to F, whatever the codes were.
  struct SentTurn
  {
    uint32_t frame = 0;
    int yaw = 0, pitch = 0;
    clock::time_point when;
  };
  constexpr auto kSentTurnLife = std::chrono::milliseconds(1500);
  constexpr size_t kMaxSentTurns = 128;
  std::deque<SentTurn> g_unapplied;
  uint32_t g_last_replayed_frame = 0;
  bool g_have_replayed_frame = false;

  bool WasReplayed(uint32_t frame)
  {
    return g_have_replayed_frame && int32_t(frame - g_last_replayed_frame) <= 0;
  }

  void DropOldSent()
  {
    auto now = clock::now();
    while (!g_unapplied.empty() &&
           (now - g_unapplied.front().when > kSentTurnLife || g_unapplied.size() > kMaxSentTurns))
    {
      g_unapplied.pop_front();
    }
  }

  void NoteSent(uint32_t frame, int yaw, int pitch)
  {
    if (frame == ~0u)
    {
      return;
    }
    // The replay may already have passed this frame (it runs after the poll
    // that finishes the record): its turn is in, do not count it twice.
    if (WasReplayed(frame))
    {
      return;
    }
    if (yaw || pitch)
    {
      g_unapplied.push_back(SentTurn{frame, yaw, pitch, clock::now()});
      DropOldSent();
    }
  }

  // The replay reached `frame`: it and every older turn (including frames
  // whose camera was not turned, which left no entry) are done.
  void NoteReplayed(uint32_t frame)
  {
    if (!g_have_replayed_frame || int32_t(frame - g_last_replayed_frame) > 0)
    {
      g_last_replayed_frame = frame;
      g_have_replayed_frame = true;
    }
    while (!g_unapplied.empty() && int32_t(g_unapplied.front().frame - frame) <= 0)
    {
      g_unapplied.pop_front();
    }
  }

  void NoteApplied(uint32_t controller, float yaw, float pitch)
  {
    std::lock_guard lock(g_mutex);
    g_predict.applied_step = ao2::decouple::WorldStep();
    g_predict.applied_controller = controller;
    g_predict.applied_yaw = yaw;
    g_predict.applied_pitch = pitch;
  }

  // The look pitch's limits. The game takes the look back within them later
  // in the step than the mouse's turn is added, so only the part of a turn
  // within them shows; the drawn view (PredictedTurn) must not add more, or
  // it looks past the limit and springs back. The on-foot limits are the
  // character's (ModePitchLimits); a narrower one (cover, another camera) is
  // learnt the moment the game cuts a turn short at it.
  float g_pitch_top_cut = 0.0f, g_pitch_bottom_cut = 0.0f;
  bool g_pitch_top_from_cut = false, g_pitch_bottom_from_cut = false;
  bool g_last_aiming = false;

  // The on-foot look limits of character `holder` (rotation units), from the
  // game's settings: aiming (AO2Character.bWasInPrecisionModeLastFrame) its
  // Precision_Aiming_Min/MaxPitch, otherwise its CameraSettings'
  // Suppression_Minimum/MaximumPitch (degrees). The first game's values
  // while the properties are not found.
  void ModePitchLimits(const uint8_t *base, uint32_t holder, bool &aiming, float &bottom, float &top)
  {
    using ao2::guest::LoadU32;
    static int32_t precision = -1, aim_min = -1, aim_max = -1, settings = -1, min = -1, max = -1;
    static uint32_t precision_mask = 0;
    if (precision < 0 || aim_min < 0 || aim_max < 0 || settings < 0 || min < 0 || max < 0)
    {
      ao2::ue3::BoolProperty(base, "AO2Character", "bWasInPrecisionModeLastFrame", precision, precision_mask);
      aim_min = ao2::ue3::PropertyOffset(base, "AO2Character", "Precision_Aiming_MinPitch");
      aim_max = ao2::ue3::PropertyOffset(base, "AO2Character", "Precision_Aiming_MaxPitch");
      settings = ao2::ue3::PropertyOffset(base, "AO2Character", "CameraSettings");
      min = ao2::ue3::PropertyOffset(base, "AO2CameraSettings", "Suppression_MinimumPitch");
      max = ao2::ue3::PropertyOffset(base, "AO2CameraSettings", "Suppression_MaximumPitch");
    }
    constexpr float kUnitsPerDegree = 65536.0f / 360.0f;
    aiming = precision >= 0 && precision_mask && (LoadU32(base, holder + precision) & precision_mask);
    uint32_t camera = settings >= 0 ? LoadU32(base, holder + settings) : 0;
    if (aiming && aim_min >= 0 && aim_max >= 0)
    {
      bottom = LoadF32(base, holder + aim_min) * kUnitsPerDegree;
      top = LoadF32(base, holder + aim_max) * kUnitsPerDegree;
    }
    else if (!aiming && camera && min >= 0 && max >= 0)
    {
      bottom = LoadF32(base, camera + min) * kUnitsPerDegree;
      top = LoadF32(base, camera + max) * kUnitsPerDegree;
    }
    else
    {
      bottom = aiming ? -14017.0f : -9102.0f;
      top = aiming ? 14017.0f : 6498.0f;
    }
    if (!(bottom < 0.0f && top > 0.0f && top - bottom < 65536.0f))
    {
      bottom = aiming ? -14017.0f : -9102.0f;
      top = aiming ? 14017.0f : 6498.0f;
    }
  }

  // Of a pitch turn from `pitch`, the part within the limits.
  float KeptPitch(float pitch, float turn, float bottom, float top)
  {
    float now = std::remainder(pitch, 65536.0f);
    float lo = std::min(bottom, now), hi = std::max(top, now);
    return std::clamp(now + turn, lo, hi) - now;
  }

  // A rotation difference in [-32768, 32768).
  float Wrap(float v)
  {
    return std::remainder(v, 65536.0f);
  }

  bool CameraRotation(const uint8_t *base, uint32_t controller, float out[2])
  {
    uint32_t camera = ao2::guest::LoadU32(base, controller + kPlayerCamera);
    if (camera < 0x40000000 || camera >= 0x80000000 || (camera & 3))
    {
      return false;
    }
    out[0] = LoadF32(base, camera + kCameraRotation);
    out[1] = LoadF32(base, camera + kCameraRotation + 4);
    return true;
  }

  // Rotation units per mouse count at the camera's field of view.
  double UnitsPerCount(float fov, bool aiming)
  {
    return kDegreesPerCount * REXCVAR_GET(ao2_mouse_sensitivity) * kRotationUnitsPerDegree * ZoomScale(fov, aiming);
  }

  // The player sprints (AO2PlayerController.bDashing). The sprint camera may
  // lead the body by only Dashing_Camera_Minimum/MaximumYaw (5 deg each way;
  // AO2CameraSettings), the body turns after it at about 0.7 deg a step, and
  // the game cuts off whatever the mouse turns beyond that window. Applied
  // at once, the mouse took the camera across the whole window, from one
  // side of the run to the other, within a few steps: a jerk. Sprinting, the
  // mouse instead moves a target within the window (what lies beyond it is
  // dropped, as the game would) and the look eases toward it.
  bool Dashing(const uint8_t *base, uint32_t controller)
  {
    static int32_t offset = -1;
    static uint32_t mask = 0;
    if (offset < 0 && !ao2::ue3::BoolProperty(base, "AO2PlayerController", "bDashing", offset, mask))
    {
      offset = -1;
      return false;
    }
    return mask && (ao2::guest::LoadU32(base, controller + offset) & mask);
  }

  // Rotation units per mouse count for this player now.
  double TurnUnits(const uint8_t *base, uint32_t controller, bool aiming)
  {
    return UnitsPerCount(CameraFov(base, controller), aiming);
  }

  // The sprint's yaw window around the body (rotation units).
  void DashYawWindow(const uint8_t *base, uint32_t holder, float &lo, float &hi)
  {
    static int32_t settings = -2, min = -1, max = -1;
    if (settings == -2)
    {
      settings = ao2::ue3::PropertyOffset(base, "AO2Character", "CameraSettings");
      min = ao2::ue3::PropertyOffset(base, "AO2CameraSettings", "Dashing_Camera_MinimumYaw");
      max = ao2::ue3::PropertyOffset(base, "AO2CameraSettings", "Dashing_Camera_MaximumYaw");
    }
    lo = -910.0f;
    hi = 910.0f;
    uint32_t camera = settings >= 0 ? ao2::guest::LoadU32(base, holder + settings) : 0;
    if (camera && min >= 0 && max >= 0)
    {
      float a = LoadF32(base, camera + min) * float(kRotationUnitsPerDegree);
      float b = LoadF32(base, camera + max) * float(kRotationUnitsPerDegree);
      if (a < b && a > -16384.0f && b < 16384.0f)
      {
        lo = a;
        hi = b;
      }
    }
  }

  // Mouse yaw turn not yet eased into the look while sprinting.
  double g_dash_pending = 0.0;
  // The pending turn is eased in with this time constant (seconds).
  constexpr double kDashEase = 0.06;

  // Of the mouse yaw `turn` (rotation units) of a step of `dt` seconds, the
  // part the look takes now; while not sprinting all of it (and what is
  // still pending). `in_flight`: turns sent that the look has not got yet
  // (online).
  double DashYawTurn(const uint8_t *base, uint32_t controller, uint32_t holder, double turn, double dt,
                     double in_flight = 0.0)
  {
    if (!REXCVAR_GET(ao2_mouse_dash_smooth) || !Dashing(base, controller))
    {
      turn += g_dash_pending;
      g_dash_pending = 0.0;
      return turn;
    }
    float lo, hi;
    DashYawWindow(base, holder, lo, hi);
    float body = float(int32_t(ao2::guest::LoadU32(base, holder + kPawnRotation + 4)));
    float lead = std::remainder(LoadF32(base, holder + kLookRotation + 4) + float(in_flight) - body, 65536.0f);
    // Within the window only; never a turn the mouse did not make (a lead
    // already outside the window is the game's to bring back).
    double low = std::min(0.0, double(lo - kDashSlack - lead)), high = std::max(0.0, double(hi + kDashSlack - lead));
    g_dash_pending = std::clamp(g_dash_pending + turn, low, high);
    double take = g_dash_pending * (1.0 - std::exp(-std::clamp(dt, 0.0, 0.25) / kDashEase));
    g_dash_pending -= take;
    return take;
  }

  // ---------------------------------------------------------------------
  // Whether the game is taking the look, and what it took
  // ---------------------------------------------------------------------

  // The camera looks where the look is, or did within the last few steps
  // (the aiming camera and online turns ease after it).
  struct CamCheck
  {
    bool evidence = false;
    float off = -1.0f;
  };

  float g_look_hist[6][2] = {}; // the look at the start of the last steps
  int g_look_hist_count = 0;
  uint32_t g_look_hist_controller = 0;
  uint32_t g_live_controller = 0;
  uint32_t g_live_holder = 0;
  bool g_accepted = true;
  bool g_cam_ok = true;
  int g_cam_bad = 0;

  void NoteLookStart(uint32_t controller, float pitch, float yaw)
  {
    if (controller != g_look_hist_controller)
    {
      g_look_hist_controller = controller;
      g_look_hist_count = 0;
    }
    for (int i = 5; i > 0; --i)
    {
      g_look_hist[i][0] = g_look_hist[i - 1][0];
      g_look_hist[i][1] = g_look_hist[i - 1][1];
    }
    g_look_hist[0][0] = pitch;
    g_look_hist[0][1] = yaw;
    g_look_hist_count = std::min(g_look_hist_count + 1, 6);
  }

  CamCheck CheckCamera(const uint8_t *base, uint32_t controller, float after_pitch, float after_yaw)
  {
    CamCheck c;
    float cam[2];
    if (!CameraRotation(base, controller, cam) || g_look_hist_count == 0)
    {
      return c;
    }
    c.evidence = true;
    // The camera follows the look with a lag: the look of this step (after
    // the turn) or of one of the last few steps.
    c.off = std::max(std::fabs(Wrap(cam[0] - after_pitch)), std::fabs(Wrap(cam[1] - after_yaw)));
    for (int i = 0; i < g_look_hist_count; ++i)
    {
      float off = std::max(std::fabs(Wrap(cam[0] - g_look_hist[i][0])),
                           std::fabs(Wrap(cam[1] - g_look_hist[i][1])));
      c.off = std::min(c.off, off);
    }
    return c;
  }

  // The camera's view target is not the player's pawn or its camera actor.
  // An unknown owner (0) does not turn the prediction off: the camera check
  // above covers that case.
  bool ViewTargetBad(const uint8_t *base, uint32_t controller, uint32_t holder, uint32_t &target_out)
  {
    static int32_t view_target = -2, owner = -2, instigator = -2;
    if (view_target == -2)
    {
      view_target = ao2::ue3::PropertyOffset(base, "Camera", "ViewTarget");
      owner = ao2::ue3::PropertyOffset(base, "Actor", "Owner");
      instigator = ao2::ue3::PropertyOffset(base, "Actor", "Instigator");
    }
    target_out = 0;
    if (view_target < 0)
    {
      return false;
    }
    uint32_t camera = ao2::guest::LoadU32(base, controller + kPlayerCamera);
    if (camera < 0x40000000 || camera >= 0x80000000 || (camera & 3))
    {
      return false;
    }
    uint32_t target = ao2::guest::LoadU32(base, camera + uint32_t(view_target));
    target_out = target;
    if (!target || target == holder || !ao2::ue3::IsLive(base, target))
    {
      return false;
    }
    auto is_player = [&](uint32_t who) { return who == holder || who == controller; };
    uint32_t target_owner = owner >= 0 ? ao2::guest::LoadU32(base, target + uint32_t(owner)) : 0;
    if (is_player(target_owner))
    {
      return false;
    }
    uint32_t target_instigator = instigator >= 0 ? ao2::guest::LoadU32(base, target + uint32_t(instigator)) : 0;
    if (is_player(target_instigator))
    {
      return false;
    }
    // Only a known foreign owner says the camera is not the player's.
    return target_owner != 0;
  }

  // What the game did with this step's turn. The recoil velocities are the
  // game's own (+3184 weapon, +3208 hit, rotation units per second): the
  // native UpdateLookingAction adds them x dt after our injection, so they
  // are known exactly and do not count as "the game ignored the mouse".
  struct Measure
  {
    bool evidence = false;
    bool accepted = true;
    bool pitch_cut = false;
    double expected_pitch = 0.0, expected_yaw = 0.0; // within the known limits
    double kept_pitch = 0.0, kept_yaw = 0.0;         // what the game did with it
    double mouse_pitch = 0.0, mouse_yaw = 0.0;       // the part of the turn the mouse made
    float after_pitch = 0.0f;
  };

  Measure MeasureStep(const uint8_t *base, uint32_t controller, double dt, float before_pitch, float before_yaw,
                      float injected_pitch, float injected_yaw, float after_pitch, float after_yaw, float bottom,
                      float top, bool dashing)
  {
    Measure m;
    float weapon[2] = {LoadF32(base, controller + 3184), LoadF32(base, controller + 3188)};
    float hit[2] = {LoadF32(base, controller + 3208), LoadF32(base, controller + 3212)};
    double recoil_pitch = (double(weapon[0]) + hit[0]) * dt;
    double recoil_yaw = (double(weapon[1]) + hit[1]) * dt;
    double asked_pitch = Wrap(injected_pitch - before_pitch);
    double asked_yaw = Wrap(injected_yaw - before_yaw);
    double kept_pitch = Wrap(after_pitch - injected_pitch);
    double kept_yaw = Wrap(after_yaw - injected_yaw);
    m.after_pitch = after_pitch;
    m.kept_pitch = kept_pitch;
    m.kept_yaw = kept_yaw;
    // The native takes the look back within the game's limits later in the
    // step: only the part of the turn within them is expected.
    m.expected_pitch = KeptPitch(injected_pitch, float(asked_pitch + recoil_pitch), bottom, top);
    m.expected_yaw = asked_yaw + recoil_yaw;
    // The game cut a turn short at a limit narrower than the known one (cover,
    // another camera). A hold (a cutscene) leaves nothing at all and is no cut.
    m.pitch_cut = (m.expected_pitch > kAcceptMin && kept_pitch > 0.0 && kept_pitch < m.expected_pitch - 1.0) ||
                  (m.expected_pitch < -kAcceptMin && kept_pitch < 0.0 && kept_pitch > m.expected_pitch + 1.0);
    auto axis_ok = [](double expected, double kept) {
      if (std::fabs(expected) < kAcceptMin)
      {
        return true;
      }
      return kept * (expected > 0 ? 1.0 : -1.0) >= kAcceptFraction * std::fabs(expected);
    };
    m.evidence = std::fabs(m.expected_pitch) >= kAcceptMin || std::fabs(m.expected_yaw) >= kAcceptMin;
    // Sprinting, the yaw window is the game's own and DashYawTurn already
    // keeps the turn in it; only the pitch is judged.
    m.accepted = (axis_ok(m.expected_pitch, kept_pitch) || m.pitch_cut) &&
                 (dashing || axis_ok(m.expected_yaw, kept_yaw));
    auto mouse_part = [](double asked, double kept, double recoil) {
      double v = kept - recoil;
      if (asked > 0)
      {
        return std::clamp(v, 0.0, asked);
      }
      if (asked < 0)
      {
        return std::clamp(v, asked, 0.0);
      }
      return 0.0;
    };
    m.mouse_pitch = mouse_part(asked_pitch, kept_pitch, recoil_pitch);
    m.mouse_yaw = mouse_part(asked_yaw, kept_yaw, recoil_yaw);
    return m;
  }

  // The accepted turn the drawn view has not got yet: the sprint's pending
  // yaw, and online the turns sent whose frames the replay has not reached.
  struct Debt
  {
    double yaw = 0.0, pitch = 0.0;
  };

  Debt UnreplayedNetworkTurn()
  {
    Debt d{g_send_yaw, g_send_pitch};
    if (g_send_frame != ~0u && WasReplayed(g_send_frame))
    {
      d.yaw -= DecodeTurn(g_sent_yaw);
      d.pitch -= DecodeTurn(g_sent_pitch);
    }
    for (const SentTurn &t : g_unapplied)
    {
      d.yaw += DecodeTurn(t.yaw);
      d.pitch += DecodeTurn(t.pitch);
    }
    return d;
  }

  Debt CurrentDebt(bool network)
  {
    Debt d = network ? UnreplayedNetworkTurn() : Debt{};
    d.yaw += g_dash_pending;
    return d;
  }

  // The game's flags and the measurement -> g_predict. Hard cases (a
  // cinematic, another camera) drop the prediction at once; a measurement
  // miss fades it out in PredictedTurn.
  bool UpdateLive(uint32_t controller, uint32_t holder, bool cinematic, bool matinee, bool dashing, bool aiming,
                  const Measure &m, const CamCheck &cam, bool view_bad, uint32_t view_target, float dash_lo,
                  float dash_hi, const Debt &debt, float configured_bottom, float configured_top)
  {
    bool new_player = controller != g_live_controller || holder != g_live_holder;
    if (new_player)
    {
      g_live_controller = controller;
      g_live_holder = holder;
      g_accepted = true;
      g_cam_ok = true;
      g_cam_bad = 0;
      g_last_aiming = aiming;
      g_pitch_top_from_cut = g_pitch_bottom_from_cut = false;
    }
    if (m.evidence)
    {
      g_accepted = m.accepted;
    }
    if (cam.evidence)
    {
      if (cam.off > kMaxCameraOff)
      {
        if (++g_cam_bad >= 2)
        {
          g_cam_ok = false;
        }
      }
      else
      {
        // Within the tolerance it is the player's camera again. (A fixed
        // offset between the POV and the look, if there is one, must not
        // leave the prediction off forever.)
        g_cam_bad = 0;
        g_cam_ok = true;
      }
    }
    if (aiming != g_last_aiming)
    {
      g_last_aiming = aiming;
      g_pitch_top_from_cut = g_pitch_bottom_from_cut = false;
    }
    // A story matinee is a fast "off"; when the look and the camera are
    // plainly ours (an ambient one), the measurement has the last word.
    bool hard = cinematic || view_bad || (matinee && !(g_accepted && g_cam_ok));
    if (!hard)
    {
      if (m.pitch_cut)
      {
        if (m.expected_pitch > 0.0)
        {
          g_pitch_top_cut = m.after_pitch;
          g_pitch_top_from_cut = true;
        }
        else
        {
          g_pitch_bottom_cut = m.after_pitch;
          g_pitch_bottom_from_cut = true;
        }
      }
      else if (g_pitch_top_from_cut && m.mouse_pitch > 0.0 && m.after_pitch > g_pitch_top_cut + 1.0f)
      {
        // The game let the mouse's own turn past a learnt limit: it is wider
        // now (cover ended), so forget it.
        g_pitch_top_from_cut = false;
      }
      else if (g_pitch_bottom_from_cut && m.mouse_pitch < 0.0 && m.after_pitch < g_pitch_bottom_cut - 1.0f)
      {
        g_pitch_bottom_from_cut = false;
      }
    }
    float bottom = g_pitch_bottom_from_cut ? g_pitch_bottom_cut : configured_bottom;
    float top = g_pitch_top_from_cut ? g_pitch_top_cut : configured_top;
    if (!(bottom < 0.0f && top > 0.0f && top - bottom < 65536.0f))
    {
      bottom = configured_bottom;
      top = configured_top;
      g_pitch_top_from_cut = g_pitch_bottom_from_cut = false;
    }
    bool live = !hard && g_accepted && g_cam_ok;
    std::lock_guard lock(g_mutex);
    if (new_player || (live && !g_predict.live))
    {
      // Fade in from nothing: the first predicted frame must not jump.
      g_predict.blend = 0.0f;
      g_predict.blend_at = clock::now();
    }
    g_predict.controller = controller;
    g_predict.live_at = clock::now();
    g_predict.live = live;
    g_predict.hard_off = hard;
    if (hard)
    {
      g_predict.blend = 0.0f;
    }
    g_predict.dashing = dashing;
    g_predict.aiming = aiming;
    g_predict.accepted = g_accepted;
    g_predict.cam_ok = g_cam_ok;
    g_predict.matinee = matinee;
    g_predict.cinematic = cinematic;
    g_predict.cam_off = cam.off;
    g_predict.view_target = view_target;
    g_predict.view_target_bad = view_bad;
    g_predict.dash_lo = dash_lo;
    g_predict.dash_hi = dash_hi;
    g_predict.debt_yaw = live ? float(debt.yaw) : 0.0f;
    g_predict.debt_pitch = live ? float(debt.pitch) : 0.0f;
    g_predict.limit_bottom = bottom;
    g_predict.limit_top = top;
    return live;
  }


  // A replayed turn code of a controller id for lockstep frame `frame` (set,
  // not added: a frame's code may arrive more than once).
  void ReplayedTurn(const uint8_t *base, uint32_t controller_id, uint32_t frame, bool x, int code)
  {
    uint32_t controller = ControllerOf(base, controller_id);
    if (!controller)
    {
      return;
    }
    uint32_t sync = ao2::coop::SyncFrame(base);
    PendingTurn &p = g_pending[controller];
    if (p.sync != sync)
    {
      p = PendingTurn{frame, sync, 0, 0};
    }
    (x ? p.yaw : p.pitch) = code;
    if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
    {
      std::fprintf(DebugLog(), "replay frame=%u ctrl_id=%u ctrl=%08X %s=%d\n", frame, controller_id, controller,
                   x ? "yaw" : "pitch", code);
      std::fflush(DebugLog());
    }
  }

  void InjectAxis(PPCContext &ctx, uint8_t *base, uint32_t axis_obj, uint32_t viewport, uint32_t name_global,
                  int code)
  {
    // Recorded as int(value * 127), replayed as int / 127: a quarter step
    // away from zero survives both roundings.
    double value = (double(code) + (code < 0 ? -0.25 : 0.25)) / 127.0;
    PPCContext saved = ctx;
    ctx.r1.u64 = ao2::guest::ScratchStack(saved);
    ctx.r3.u64 = axis_obj;
    ctx.r4.u64 = viewport;
    ctx.r5.u64 = ao2::mouse::KeyboardUser(); // the pad of this machine's player
    ctx.r6.u64 = LoadName(base, name_global);
    ctx.f1.f64 = double(float(value));
    ctx.f2.f64 = 1.0 / 60.0;
    rex::runtime::ResolveIndirectFunction(kGameplayInputAxis)(ctx, base);
    ctx = saved;
  }
} // namespace

namespace ao2::mouse
{
  void Attach(rex::ui::Window *window)
  {
    if (!window || g_window)
    {
      return;
    }
    g_window = window;
    // Above the input drivers (0), below the ImGui overlays (64).
    window->AddInputListener(&g_listener, 32);
  }

  namespace
  {
    bool wheel_held = false;
    float wheel_x = 0, wheel_y = 0;
    uint16_t wheel_pending = 0, wheel_direction = 0, wheel_last = 0;
    clock::time_point wheel_pressed, wheel_ready;
  }

  uint16_t WheelDirection(bool held, bool manual_input)
  {
    std::lock_guard lock(g_mutex);
    if (!held || !wheel_held || manual_input)
    {
      wheel_x = wheel_y = 0;
      wheel_pending = wheel_direction = wheel_last = 0;
      wheel_ready = manual_input ? clock::now() + std::chrono::milliseconds(35) : clock::time_point{};
    }
    wheel_held = held;
    const auto now = clock::now();
    // Let the game see a D-pad press and release across its input polls.
    // A held synthetic direction prevents later keys from getting an edge.
    if (wheel_direction && now - wheel_pressed >= std::chrono::milliseconds(60))
    {
      wheel_direction = 0;
      wheel_ready = now + std::chrono::milliseconds(35);
    }
    if (!wheel_direction && wheel_pending && now >= wheel_ready)
    {
      wheel_last = wheel_direction = wheel_pending;
      wheel_pending = 0;
      wheel_pressed = now;
    }
    return wheel_direction;
  }

  void InjectDelta(float dx, float dy)
  {
    std::lock_guard lock(g_mutex);
    if (wheel_held)
    {
      wheel_x += dx;
      wheel_y += dy;
      if (std::max(std::abs(wheel_x), std::abs(wheel_y)) >= 14.0f)
      {
        // Down opens the shop. Only an explicit D-pad/key press may select it.
        const uint16_t direction = std::abs(wheel_x) > std::abs(wheel_y) ? (wheel_x < 0 ? 4 : 8)
                                                                              : (wheel_y < 0 ? 1 : 0);
        if (direction)
          wheel_pending = direction != wheel_last ? direction : 0;
        wheel_x = wheel_y = 0;
      }
      return;
    }
    if (clock::now() - g_last_take > kStaleDelta)
    {
      g_dx = 0.0f;
      g_dy = 0.0f;
    }
    g_dx += dx;
    g_dy += dy;
  }

  bool PlayerInControl()
  {
    auto seen = clock::time_point(clock::duration(g_player_seen.load(std::memory_order_relaxed)));
    return clock::now() - seen < kNativeIdle;
  }

  uint32_t KeyboardUser()
  {
    using Fn = uint32_t (*)();
    static Fn fn = []() -> Fn {
      HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
      return runtime ? reinterpret_cast<Fn>(GetProcAddress(runtime, "rex_input_keyboard_user")) : nullptr;
    }();
    return fn ? fn() : 0;
  }

  uint32_t ThisMachinesController(const uint8_t *base)
  {
    return LockstepController(base);
  }

  bool TakeStickFallback(int32_t &rx, int32_t &ry)
  {
    // The game turns turrets, vehicle cameras etc. from the stick through
    // its aiming graph (a dead zone, then the push to a power, and an
    // acceleration while pushed far). A stick deflection proportional to the
    // mouse movement lost small movements in the dead zone and made larger
    // ones jump. The mouse speed is turned into the deflection that undoes
    // that curve, so the turn speed follows the mouse linearly: full speed at
    // kStickFullCountsPerSecond counts per second (x
    // ao2_mouse_stick_sensitivity), kept under the acceleration threshold.
    constexpr double kDeadZone = 0.125;
    constexpr double kExponent = 2.0;
    constexpr double kMaxPush = 0.88;
    constexpr double kStickFullCountsPerSecond = 1500.0;
    static clock::time_point last;
    static int32_t held_x = 0, held_y = 0;
    if (ao2::menumouse::MenuUp() && ao2::menumouse::TopScreen().ends_with("G01_WeaponCustomization"))
    {
      float dx, dy;
      TakeDelta(dx, dy);
      held_x = held_y = 0;
      return false;
    }
    if (NativeActive())
    {
      held_x = held_y = 0;
      return false;
    }
    auto now = clock::now();
    double dt = std::chrono::duration<double>(now - last).count();
    if (dt < 0.008 && (held_x || held_y))
    {
      // Polled again within the frame: the same deflection.
      rx = held_x;
      ry = held_y;
      return true;
    }
    last = now;
    float dx, dy;
    TakeDelta(dx, dy);
    if (dx == 0.0f && dy == 0.0f)
    {
      held_x = held_y = 0;
      return false;
    }
    dt = std::clamp(dt, 0.008, 0.05);
    double full = kStickFullCountsPerSecond / REXCVAR_GET(ao2_mouse_stick_sensitivity);
    auto push = [&](double counts) -> int32_t {
      if (counts == 0.0)
      {
        return 0;
      }
      double speed = std::min(std::fabs(counts) / dt / full, 1.0);
      double deflection = kDeadZone + (kMaxPush - kDeadZone) * std::pow(speed, 1.0 / kExponent);
      return int32_t(std::copysign(deflection * 32767.0, counts));
    };
    held_x = rx = push(dx);
    held_y = ry = push(REXCVAR_GET(ao2_mouse_invert_y) ? dy : -dy);
    if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
    {
      std::fprintf(DebugLog(), "stick dt=%.4f mouse=(%.1f,%.1f) -> (%d,%d)\n", dt, dx, dy, rx, ry);
      std::fflush(DebugLog());
    }
    return true;
  }

  void AfterPadPoll(PPCContext &ctx, uint8_t *base, uint32_t viewport)
  {
    if (!REXCVAR_GET(ao2_mouse_aim) || !ao2::coop::InNetworkGame(base) ||
        std::this_thread::get_id() != g_game_thread.load(std::memory_order_relaxed))
    {
      return;
    }
    uint32_t axis_obj = ao2::guest::LoadU32(base, viewport + 52);
    uint32_t vtable = axis_obj ? ao2::guest::LoadU32(base, axis_obj) : 0;
    if (!vtable || ao2::guest::LoadU32(base, vtable + 24) != kGameplayInputAxis)
    {
      return;
    }
    uint32_t frame = ao2::coop::SyncFrame(base);
    if (frame != g_send_frame)
    {
      if (g_send_frame != ~0u && (frame == ~0u || frame < g_send_frame))
      {
        g_unapplied.clear();
        g_have_replayed_frame = false;
        g_send_yaw = g_send_pitch = 0.0;
      }
      else if (g_send_frame != ~0u)
      {
        // Only the sender's own code consumes its accumulated raw motion.
        // Replayed codes can come from earlier buffered records. Charging
        // them to this accumulator feeds that old motion back into the input.
        NoteSent(g_send_frame, g_sent_yaw, g_sent_pitch);
        g_send_yaw -= DecodeTurn(g_sent_yaw);
        g_send_pitch -= DecodeTurn(g_sent_pitch);
      }
      g_sent_yaw = g_sent_pitch = 0;
      g_send_frame = frame;
    }
    if (frame == ~0u)
    {
      return;
    }
    // Where this player's camera is not turned by UpdateLookingAction
    // (vehicles, turrets, cutscenes) the mouse stays on the right stick,
    // which is lockstep input as well.
    uint32_t controller = g_local_controller.load(std::memory_order_relaxed);
    if (!NativeActive() || !controller)
    {
      g_send_yaw = g_send_pitch = 0.0;
      g_sent_yaw = g_sent_pitch = 0;
      return;
    }
    float dx, dy;
    TakeDelta(dx, dy);
    // Polls come at their own pace: the sprint's easing goes by the clock.
    static clock::time_point last_poll;
    auto now = clock::now();
    double poll_dt = std::chrono::duration<double>(now - last_poll).count();
    last_poll = now;
    uint32_t holder = ao2::guest::LoadU32(base, controller + kHolder);
    bool aiming = false;
    float bottom, top;
    if (holder)
    {
      ModePitchLimits(base, holder, aiming, bottom, top);
    }
    double units = TurnUnits(base, controller, aiming);
    const double in_flight = UnreplayedNetworkTurn().yaw;
    g_send_yaw += holder ? DashYawTurn(base, controller, holder, dx * units, poll_dt, in_flight) : dx * units;
    if (dy != 0.0f)
    {
      bool invert = REXCVAR_GET(ao2_mouse_invert_y);
      g_send_pitch += (invert ? dy : -dy) * units;
    }
    // An axis overwrites the record's previous value of this frame, so the
    // frame's running total is (re)sent on every poll while it is not zero.
    int yaw = EncodeTurn(g_send_yaw);
    int pitch = EncodeTurn(g_send_pitch);
    if (yaw != 0 || g_sent_yaw != 0)
    {
      InjectAxis(ctx, base, axis_obj, viewport, kNameMouseX, yaw);
    }
    if (pitch != 0 || g_sent_pitch != 0)
    {
      InjectAxis(ctx, base, axis_obj, viewport, kNameMouseY, pitch);
    }
    g_sent_yaw = yaw;
    g_sent_pitch = pitch;
    if (REXCVAR_GET(ao2_mouse_debug) && (yaw || pitch) && DebugLog())
    {
      std::fprintf(DebugLog(), "send frame=%u yaw=%d pitch=%d (codes; left %.1f %.1f) ctrl=%08X\n", frame, yaw,
                   pitch, g_send_yaw - DecodeTurn(yaw), g_send_pitch - DecodeTurn(pitch), controller);
      std::fflush(DebugLog());
    }
  }

  bool PredictedTurn(const uint8_t *base, uint32_t controller, uint32_t step, float view_fraction,
                     float &pitch, float &yaw)
  {
    pitch = yaw = 0.0f;
    if (!REXCVAR_GET(ao2_mouse_aim) || !REXCVAR_GET(ao2_predict_camera) || !controller)
    {
      return false;
    }
    if (ao2::coop::InNetworkGame(base) && !TakesMouse(base, controller))
    {
      return false;
    }
    uint32_t holder = ao2::guest::LoadU32(base, controller + kHolder);
    if (!holder || ao2::guest::LoadU32(base, controller + kPawn) != holder)
    {
      return false;
    }
    // Sprinting and cinematics own the drawn camera. Some story Matinees
    // keep bCinematicMode clear, so check the sequence state as well.
    if (Dashing(base, controller) || (ao2::guest::LoadU32(base, controller + kCinematicFlags) & kCinematicMode) ||
        ao2::skip::StoryMatineePlaying() || ao2::skip::DirectedMatineePlaying() || ao2::skip::MoviePlaying())
    {
      return false;
    }
    // Some Matinees drive the gameplay camera directly without a director.
    // Only use the angle check during a Matinee: the gameplay camera itself
    // can lag behind a quick mouse turn.
    if (ao2::skip::MatineePlaying())
    {
      float view[2];
      constexpr float kMaxCameraOffset = 4096.0f; // 22.5 degrees
      if (!CameraRotation(base, controller, view) ||
          !(std::abs(std::remainder(view[0] - LoadF32(base, holder + kLookRotation), 65536.0f)) <= kMaxCameraOffset &&
            std::abs(std::remainder(view[1] - LoadF32(base, holder + kLookRotation + 4), 65536.0f)) <= kMaxCameraOffset))
      {
        return false;
      }
    }
    // One snapshot: the state and the mouse movement not taken yet.
    PredictState st;
    float dx, dy;
    {
      std::lock_guard lock(g_mutex);
      st = g_predict;
      auto now = clock::now();
      if (controller != st.controller || now - st.live_at > kLiveTimeout)
      {
        g_predict.blend = 0.0f;
        return false;
      }
      bool stale = now - g_last_take > kStaleDelta;
      dx = stale ? 0.0f : g_dx;
      dy = stale ? 0.0f : g_dy;
      // The blend goes on at once, off over kPredictEase (hard cuts are
      // already 0). The render thread is its only writer.
      double dt = std::clamp(std::chrono::duration<double>(now - st.blend_at).count(), 0.0, 0.1);
      st.blend_at = now;
      double target = st.live ? 1.0 : 0.0;
      double step_by = dt / kPredictEase;
      st.blend = target > st.blend ? std::min(target, st.blend + step_by)
                                   : std::max(target, st.blend - step_by);
      if (st.hard_off)
      {
        st.blend = 0.0;
      }
      g_predict.blend = st.blend;
      g_predict.blend_at = st.blend_at;
    }
    if (st.blend <= 0.0)
    {
      return false;
    }
    bool invert = REXCVAR_GET(ao2_mouse_invert_y);
    double units = TurnUnits(base, controller, st.aiming);
    double ahead_pitch = st.debt_pitch + (invert ? dy : -dy) * units;
    double ahead_yaw;
    if (st.dashing)
    {
      // The sprint's window is the game's own: the debt is already inside
      // it, only the new delta is clamped, and only in the direction the
      // mouse moved (a lead outside the window is the game's to bring back).
      float body = float(int32_t(ao2::guest::LoadU32(base, holder + kPawnRotation + 4)));
      float look = LoadF32(base, holder + kLookRotation + 4);
      double base_lead = std::remainder(double(look) + st.debt_yaw - body, 65536.0);
      double lo = std::min(0.0, double(st.dash_lo) - kDashSlack - base_lead);
      double hi = std::max(0.0, double(st.dash_hi) + kDashSlack - base_lead);
      double turn = std::clamp(dx * units, lo, hi);
      ahead_yaw = st.debt_yaw + turn;
    }
    else
    {
      ahead_yaw = st.debt_yaw + dx * units;
    }
    // The game keeps the look pitch within its limits; the prediction must
    // not look past them (it would spring back).
    ahead_pitch = KeptPitch(LoadF32(base, holder + kLookRotation), float(ahead_pitch), st.limit_bottom,
                            st.limit_top);
    // Add only the part of the last turn missing from the view drawn.
    if (st.applied_step == step && st.applied_controller == controller)
    {
      ahead_yaw += (1.0 - view_fraction) * st.applied_yaw;
      ahead_pitch += (1.0 - view_fraction) * st.applied_pitch;
    }
    double w = st.blend * st.blend * (3.0 - 2.0 * st.blend);
    yaw = float(ahead_yaw * w);
    pitch = std::clamp(float(ahead_pitch * w), -kMaxPitchStep, kMaxPitchStep);
    return yaw != 0.0f || pitch != 0.0f;
  }
} // namespace ao2::mouse

// Lockstep replay of one player's frame record (r3 = record). The record's
// axes (+256, 8 bytes each: key table index, int(value * 127); count at
// +320) go to the viewport's input chain; its player is +616 in a network
// game, else +612 (as the replay picks it, sub_82C6F930 on the frame sync
// object). The mouse turn is taken from the record itself and is out of it
// (0) while the game replays it: MouseX / MouseY are the mouse's own keys and
// should not reach the game's input bindings too.
extern "C" REX_FUNC(__imp__sub_82C6FF88);
extern "C" REX_FUNC(sub_82C6FF88)
{
  uint32_t record = ctx.r3.u32;
  if (!record || !ao2::coop::InNetworkGame(base))
  {
    __imp__sub_82C6FF88(ctx, base);
    return;
  }
  ao2::coop::NoteReplayedFrameMs(ao2::guest::LoadU32(base, record + 52),
                                 int32_t(ao2::guest::LoadU32(base, record + 56)));
  uint32_t record_frame = ao2::guest::LoadU32(base, record + 52);
  uint32_t sync = ao2::guest::LoadU32(base, kFrameSync);
  bool network = sync && ao2::guest::Call(ctx, base, kSyncIsNetwork, ao2::guest::ScratchStack(ctx), sync) != 0;
  uint32_t controller_id = ao2::guest::LoadU32(base, record + (network ? 616 : 612));
  uint32_t count = std::min<uint32_t>(ao2::guest::LoadU32(base, record + 320), 8);
  uint32_t taken_at[8], taken_value[8];
  uint32_t taken = 0;
  for (uint32_t i = 0; i < count; ++i)
  {
    uint32_t key = ao2::guest::LoadU32(base, record + 256 + i * 8);
    if (key != kKeyMouseX && key != kKeyMouseY)
    {
      continue;
    }
    uint32_t at = record + 260 + i * 8;
    uint32_t value = ao2::guest::LoadU32(base, at);
    ReplayedTurn(base, controller_id, record_frame, key == kKeyMouseX,
                 std::clamp(int(int32_t(value)), -kTurnCodeMax, kTurnCodeMax));
    ao2::guest::StoreU32(base, at, 0);
    taken_at[taken] = at;
    taken_value[taken] = value;
    ++taken;
  }
  // The weapon keys' events (action_keys.cpp).
  ao2::actionkeys::ReplayKeys weapon_keys;
  ao2::actionkeys::BeforeReplay(base, record, weapon_keys);
  __imp__sub_82C6FF88(ctx, base);
  for (uint32_t n = 0; n < taken; ++n)
  {
    ao2::guest::StoreU32(base, taken_at[n], taken_value[n]);
  }
  ao2::actionkeys::AfterReplay(ctx, base, record, controller_id, weapon_keys);
}

// AO2PlayerController::UpdateLookingAction (r3 = controller, f1 = dt).
extern "C" REX_FUNC(__imp__sub_82467AC0);
static void UpdateLookingAction(PPCContext &ctx, uint8_t *base);
extern "C" REX_FUNC(sub_82467AC0)
{
  // The recoil of shots and hits as at the console's 30 FPS (recoil.cpp).
  uint32_t controller = ctx.r3.u32;
  ao2::decouple::LogExtraDrawCall("UpdateLookingAction", ctx, base);
  ao2::recoil::BeforeLook(base, controller, ctx.f1.f64);
  UpdateLookingAction(ctx, base);
  ao2::recoil::AfterLook(base, controller);
}

static void UpdateLookingAction(PPCContext &ctx, uint8_t *base)
{
  uint32_t controller = ctx.r3.u32;
  uint32_t holder = controller ? ao2::guest::LoadU32(base, controller + kHolder) : 0;
  g_game_thread.store(std::this_thread::get_id(), std::memory_order_relaxed);
  bool takes = controller && TakesMouse(base, controller);
  if (takes)
  {
    g_player_seen.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);
  }
  // Driving or on a turret (the controller's pawn is not the character) the
  // view is that pawn's camera: a turn added here would show nowhere.
  bool on_foot = holder && ao2::guest::LoadU32(base, controller + kPawn) == holder;
  bool local = takes && on_foot && REXCVAR_GET(ao2_mouse_aim);
  uint32_t rotation = holder + kLookRotation;
  bool aiming = false;
  float bottom = -9102.0f, top = 6498.0f;
  bool dashing = false;
  float before_pitch = 0.0f, before_yaw = 0.0f, injected_pitch = 0.0f, injected_yaw = 0.0f;
  if (local)
  {
    g_native_seen.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    before_pitch = LoadF32(base, rotation);
    before_yaw = LoadF32(base, rotation + 4);
    NoteLookStart(controller, before_pitch, before_yaw);
    ModePitchLimits(base, holder, aiming, bottom, top);
    dashing = Dashing(base, controller);
  }

  if (ao2::coop::InNetworkGame(base))
  {
    // Online co-op: the turn this controller's player sent for this frame,
    // replayed identically on both machines (see the top of this file) -
    // whatever this machine's own settings are.
    if (local)
    {
      g_local_controller.store(controller, std::memory_order_relaxed);
      NoteApplied(controller, 0.0f, 0.0f);
    }
    auto it = g_pending.find(controller);
    if (it != g_pending.end())
    {
      PendingTurn p = it->second;
      g_pending.erase(it);
      if (on_foot && p.sync == ao2::coop::SyncFrame(base))
      {
        if (local && p.frame != ~0u)
        {
          // The frame's replay is done for this player, turn or no turn:
          // everything sent up to that frame is in.
          NoteReplayed(p.frame);
        }
        if (p.yaw || p.pitch)
        {
          float pitch_step = std::clamp(float(DecodeTurn(p.pitch)), -kMaxPitchStep, kMaxPitchStep);
          float pitch = LoadF32(base, rotation);
          StoreF32(base, rotation + 4, LoadF32(base, rotation + 4) + float(DecodeTurn(p.yaw)));
          StoreF32(base, rotation, pitch + pitch_step);
          if (local)
          {
            NoteApplied(controller, float(DecodeTurn(p.yaw)), KeptPitch(pitch, pitch_step, bottom, top));
          }
          if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
          {
            std::fprintf(DebugLog(), "apply frame=%u ctrl=%08X yaw=%d pitch=%d\n", p.frame, controller, p.yaw,
                         p.pitch);
            std::fflush(DebugLog());
          }
        }
      }
    }
    if (local)
    {
      // What the replay left in the look: the native may still add the
      // stick, the recoil and its own clamps, and that is what is measured.
      injected_pitch = LoadF32(base, rotation);
      injected_yaw = LoadF32(base, rotation + 4);
    }
    double dt = ctx.f1.f64;
    __imp__sub_82467AC0(ctx, base);
    if (local)
    {
      float after_pitch = LoadF32(base, rotation);
      float after_yaw = LoadF32(base, rotation + 4);
      Measure m = MeasureStep(base, controller, dt, before_pitch, before_yaw, injected_pitch, injected_yaw,
                              after_pitch, after_yaw, bottom, top, dashing);
      CamCheck cam = CheckCamera(base, controller, after_pitch, after_yaw);
      uint32_t target = 0;
      bool view_bad = ViewTargetBad(base, controller, holder, target);
      bool cinematic = (ao2::guest::LoadU32(base, controller + kCinematicFlags) & kCinematicMode) != 0;
      bool matinee = ao2::skip::StoryMatineePlaying();
      float dash_lo, dash_hi;
      DashYawWindow(base, holder, dash_lo, dash_hi);
      Debt debt = CurrentDebt(true);
      bool live = UpdateLive(controller, holder, cinematic, matinee, dashing, aiming, m, cam, view_bad, target, dash_lo,
                             dash_hi, debt, bottom, top);
      if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
      {
        std::fprintf(DebugLog(),
                     "live %d accepted %d cam %d off %.0f view %08X bad %d dash %d lift %.1f/%.1f debt %.1f/%.1f "
                     "expected %.1f/%.1f kept %.1f/%.1f limits %.0f..%.0f\n",
                     live ? 1 : 0, g_accepted ? 1 : 0, g_cam_ok ? 1 : 0, cam.off, target, view_bad ? 1 : 0,
                     dashing ? 1 : 0, g_send_yaw, g_send_pitch, debt.yaw, debt.pitch, m.expected_pitch, m.expected_yaw,
                     m.kept_pitch, m.kept_yaw, bottom, top);
        std::fflush(DebugLog());
      }
    }
    return;
  }

  if (!local)
  {
    __imp__sub_82467AC0(ctx, base);
    return;
  }

  float dx, dy;
  TakeDelta(dx, dy);
  double units = TurnUnits(base, controller, aiming);
  double yaw_step = DashYawTurn(base, controller, holder, dx * units, ctx.f1.f64);
  if (yaw_step != 0.0 || dy != 0.0f)
  {
    bool invert = REXCVAR_GET(ao2_mouse_invert_y);
    float pitch_step = std::clamp(float((invert ? dy : -dy) * units), -kMaxPitchStep, kMaxPitchStep);
    StoreF32(base, rotation + 4, float(before_yaw + yaw_step));
    StoreF32(base, rotation, before_pitch + pitch_step);
    injected_pitch = before_pitch + pitch_step;
    injected_yaw = float(before_yaw + yaw_step);
    NoteApplied(controller, float(yaw_step), KeptPitch(before_pitch, pitch_step, bottom, top));
  }
  else
  {
    injected_pitch = before_pitch;
    injected_yaw = before_yaw;
    NoteApplied(controller, 0.0f, 0.0f);
  }

  bool log = REXCVAR_GET(ao2_mouse_debug) && (dx != 0.0f || dy != 0.0f);
  double dt = ctx.f1.f64;
  __imp__sub_82467AC0(ctx, base);

  float after_pitch = LoadF32(base, rotation);
  float after_yaw = LoadF32(base, rotation + 4);
  Measure m = MeasureStep(base, controller, dt, before_pitch, before_yaw, injected_pitch, injected_yaw,
                          after_pitch, after_yaw, bottom, top, dashing);
  CamCheck cam = CheckCamera(base, controller, after_pitch, after_yaw);
  uint32_t target = 0;
  bool view_bad = ViewTargetBad(base, controller, holder, target);
  bool cinematic = (ao2::guest::LoadU32(base, controller + kCinematicFlags) & kCinematicMode) != 0;
  bool matinee = ao2::skip::StoryMatineePlaying();
  float dash_lo, dash_hi;
  DashYawWindow(base, holder, dash_lo, dash_hi);
  Debt debt = CurrentDebt(false);
  bool live = UpdateLive(controller, holder, cinematic, matinee, dashing, aiming, m, cam, view_bad, target, dash_lo,
                         dash_hi, debt, bottom, top);

  if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
  {
    std::fprintf(DebugLog(),
                 "step %u live %d accepted %d cam %d off %.0f view %08X bad %d dash %d debt %.1f/%.1f "
                 "expected %.1f/%.1f kept %.1f/%.1f limits %.0f..%.0f aiming %d matinee %d cinematic %d\n",
                 ao2::decouple::WorldStep(), live ? 1 : 0, g_accepted ? 1 : 0, g_cam_ok ? 1 : 0, cam.off, target,
                 view_bad ? 1 : 0, dashing ? 1 : 0, debt.yaw, debt.pitch, m.expected_pitch, m.expected_yaw,
                 m.kept_pitch, m.kept_yaw, bottom, top, aiming ? 1 : 0, matinee ? 1 : 0, cinematic ? 1 : 0);
  }
  if (log && DebugLog())
  {
    std::fprintf(DebugLog(), "ctrl=%08X holder=%08X dt=%.4f mouse=(%.1f,%.1f) rot (%.1f,%.1f) -> (%.1f,%.1f,%.1f)\n",
                 controller, holder, dt, dx, dy, before_pitch, before_yaw, LoadF32(base, rotation),
                 LoadF32(base, rotation + 4), LoadF32(base, rotation + 8));
    std::fflush(DebugLog());
  }
}
