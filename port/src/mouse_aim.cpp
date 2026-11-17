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
                      "Extra mouse sensitivity factor while zoomed in (camera FOV under 70 deg); the turn is "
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
                    "With ao2_decouple: the drawn camera turns with the mouse at once, before the simulation (online: "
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
  double ZoomScale(float fov)
  {
    if (!(fov > 1.0f && fov < 170.0f))
    {
      return 1.0;
    }
    constexpr double kHalfDegree = 3.14159265358979323846 / 360.0;
    double scale = std::tan(fov * kHalfDegree) / std::tan(kBaseFov * kHalfDegree);
    if (fov < kBaseFov)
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

  // Receiver: turn replayed for a controller (game thread only).
  struct PendingTurn
  {
    uint32_t frame = 0;
    int yaw = 0, pitch = 0; // turn codes
  };
  std::map<uint32_t, PendingTurn> g_pending;

  // Prediction (game thread). Turns this machine's player sent (codes of
  // finished lockstep frames) that the replay has not applied yet, oldest
  // first; lost ones age out.
  struct SentTurn
  {
    int yaw = 0, pitch = 0;
    clock::time_point when;
  };
  constexpr auto kSentTurnLife = std::chrono::milliseconds(1500);
  constexpr size_t kMaxSentTurns = 128;
  std::deque<SentTurn> g_unapplied;
  // The mouse turn the simulation applied on its last step (rotation units),
  // and for whom: the drawn view between two steps shows only part of it.
  uint32_t g_applied_step = ~0u;
  uint32_t g_applied_controller = 0;
  float g_applied_yaw = 0.0f, g_applied_pitch = 0.0f;
  uint32_t g_single_controller = 0; // single player: whose camera UpdateLookingAction turned

  void DropOldSent()
  {
    auto now = clock::now();
    while (!g_unapplied.empty() &&
           (now - g_unapplied.front().when > kSentTurnLife || g_unapplied.size() > kMaxSentTurns))
    {
      g_unapplied.pop_front();
    }
  }

  void NoteSent(int yaw, int pitch)
  {
    if (yaw || pitch)
    {
      g_unapplied.push_back(SentTurn{yaw, pitch, clock::now()});
      DropOldSent();
    }
  }

  // The replay applied one of this player's turns: it and any older ones
  // that never made it (frames the camera was not turned on) are done.
  void NoteReplayed(int yaw, int pitch)
  {
    for (size_t i = 0; i < g_unapplied.size(); ++i)
    {
      if (g_unapplied[i].yaw == yaw && g_unapplied[i].pitch == pitch)
      {
        g_unapplied.erase(g_unapplied.begin(), g_unapplied.begin() + i + 1);
        return;
      }
    }
  }

  void NoteApplied(uint32_t controller, float yaw, float pitch)
  {
    g_applied_step = ao2::decouple::WorldStep();
    g_applied_controller = controller;
    g_applied_yaw = yaw;
    g_applied_pitch = pitch;
  }

  // The look pitch's limits. The game takes the look back within them later
  // in the step than the mouse's turn is added, so only the part of a turn
  // within them shows; the drawn view (PredictedTurn) must not add more, or
  // it looks past the limit and springs back. The on-foot limits are the
  // character's (ModePitchLimits); a narrower one (cover, another camera) is
  // learnt while the game cuts the turns short at it.
  float g_pitch_top = 6498.0f, g_pitch_bottom = -9102.0f;
  bool g_pitch_asked = false;    // the last step turned the pitch...
  float g_pitch_asked_to = 0.0f; // ...to this

  // The on-foot look limits of character `holder` (rotation units), from the
  // game's settings: aiming (AO2Character.bWasInPrecisionModeLastFrame) its
  // Precision_Aiming_Min/MaxPitch, otherwise its CameraSettings'
  // Suppression_Minimum/MaximumPitch (degrees). The first game's values
  // while the properties are not found.
  void ModePitchLimits(const uint8_t *base, uint32_t holder, float &bottom, float &top)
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
    bool aiming = precision >= 0 && precision_mask && (LoadU32(base, holder + precision) & precision_mask);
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

  // The local player's pitch as a step starts, before its turn: a turn the
  // game cut short twice in a row at the same pitch marks the limit there,
  // otherwise the character's hold. (A single short turn is not a limit: a
  // shot's recoil lifts the view while the mouse pulls it down.)
  float g_cut_top_at = NAN, g_cut_bottom_at = NAN; // where the last step's turn was cut short

  void LearnPitchLimits(const uint8_t *base, uint32_t holder, float pitch)
  {
    float bottom, top;
    ModePitchLimits(base, holder, bottom, top);
    pitch = std::remainder(pitch, 65536.0f);
    bool cut_top = g_pitch_asked && pitch > 0.0f && g_pitch_asked_to > pitch + 1.0f;
    bool cut_bottom = g_pitch_asked && pitch < 0.0f && g_pitch_asked_to < pitch - 1.0f;
    g_pitch_top = cut_top && std::fabs(pitch - g_cut_top_at) <= 1.0f ? pitch : top;
    g_pitch_bottom = cut_bottom && std::fabs(pitch - g_cut_bottom_at) <= 1.0f ? pitch : bottom;
    g_cut_top_at = cut_top ? pitch : NAN;
    g_cut_bottom_at = cut_bottom ? pitch : NAN;
    g_pitch_asked = false;
  }

  // Of a pitch turn from `pitch`, the part within the limits.
  float KeptPitch(float pitch, float turn)
  {
    float now = std::remainder(pitch, 65536.0f);
    float lo = std::min(g_pitch_bottom, now), hi = std::max(g_pitch_top, now);
    return std::clamp(now + turn, lo, hi) - now;
  }

  // The local player's pitch turned by `turn` from `pitch` in this step.
  void NotePitchTurn(float pitch, float turn)
  {
    g_pitch_asked = turn != 0.0f;
    g_pitch_asked_to = std::remainder(pitch, 65536.0f) + turn;
  }

  // The game steering the look itself. Sprinting it turns the look at its
  // own pace toward where the character runs (about 132 units a step, pitch
  // held at 0) and throws the mouse's turn away; scripted moments and
  // cutscenes hold the look or move the camera on their own. The drawn view
  // must then not get the mouse's turn: it would look where the game never
  // turns and spring back. Each step of the local player is checked against
  // the last: the game must not have undone the mouse's turn, and the camera
  // (CameraCache.POV) must look where the look is (or was a step ago). The
  // look itself may move between steps: aiming and shooting, recoil lifts it
  // every shot and the mouse pulls it back, and requiring the look to start
  // where the last step left it turned the prediction off and on all the
  // time (a jerk each time). The prediction comes back after kCleanSteps
  // clean steps in a row.
  //
  // The camera may trail the look by a few steps: online the turns reach the
  // look in lockstep frames, unevenly (after a wait for the partner one frame
  // carries all the mouse moved meanwhile), and the aiming camera eases after
  // such a jump over several steps. Requiring it within one step of the look
  // took that for the game's camera, and online the prediction going off
  // drops the whole input delay's turn from the view at once.
  constexpr float kUndoneTurn = 64.0f;      // rotation units; smaller undone turns are not worth a jerk
  constexpr float kCameraTolerance = 96.0f; // ... plus a tenth of the turn (the camera's smoothing)
  constexpr int kCleanSteps = 15;
  constexpr int kCameraLagSteps = 4; // the camera may still look where the look was this many steps ago
  struct LookTrack
  {
    uint32_t controller = 0;
    uint32_t step = 0;
    bool has = false;
    float start[2] = {}; // look (pitch, yaw) as the step began
    float end[2] = {};   // ... after UpdateLookingAction
    float past[kCameraLagSteps][2] = {}; // look as the steps before that began, the latest first
    int past_count = 0;
  };
  LookTrack g_track;
  int g_clean_steps = 0;
  std::atomic<bool> g_steered{true};
  constexpr int kStoryFreeTurns = 30;
  int g_story_free_turns = 0;
  // How much of the predicted turn the view gets (0..1), eased over
  // kPredictEase seconds when the prediction goes off or on (PredictedTurn).
  constexpr double kPredictEase = 0.15;
  double g_predict_blend = 0.0;
  clock::time_point g_predict_blend_at;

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

  // The local player's step begins (before the mouse's turn); after
  // LearnPitchLimits, whose limits it uses. `game_steers`: known to be the
  // game's (a sprint, which leaves the look alone while the mouse rests and
  // cuts its turns when it moves again).
  void NoteLookStart(const uint8_t *base, uint32_t controller, uint32_t holder, bool game_steers)
  {
    uint32_t step = ao2::decouple::WorldStep();
    if (g_track.has && g_track.controller == controller && g_track.step == step)
    {
      return; // called again within the step
    }
    float start[2] = {LoadF32(base, holder + kLookRotation), LoadF32(base, holder + kLookRotation + 4)};
    float camera[2] = {};
    bool has_camera = CameraRotation(base, controller, camera);
    bool clean = false;
    bool turned = false; // the mouse turned the look on the last step
    const char *why = "no track";
    auto off = [](float a, float b) { return std::remainder(a - b, 65536.0f); };
    bool follows = has_camera && g_track.has && g_track.controller == controller && g_track.step + 1 == step;
    if (!follows)
    {
      g_track.past_count = 0;
    }
    if (follows)
    {
      why = nullptr;
      turned = std::fabs(off(g_track.end[1], g_track.start[1])) > 1.0f;
      float pitch = std::remainder(start[0], 65536.0f);
      bool pitch_free = pitch > g_pitch_bottom + 2.0f && pitch < g_pitch_top - 2.0f;
      clean = true;
      for (int i = 0; i < 2 && clean; i++)
      {
        // The game threw the mouse's turn of the last step away: the look is
        // back where that step began. Moves of the look added to the turn
        // (recoil, the aim settling) leave it in place and are fine: the
        // drawn view still gets the mouse's turn on top of them.
        float mouse_turn = off(g_track.end[i], g_track.start[i]);
        float look_turn = off(start[i], g_track.start[i]);
        if ((i == 1 || pitch_free) && std::fabs(mouse_turn) > kUndoneTurn &&
            std::fabs(look_turn) <= 0.5f * std::fabs(mouse_turn))
        {
          clean = false;
          why = i ? "yaw undone" : "pitch undone";
        }
      }
      for (int i = 0; i < 2 && clean; i++)
      {
        // The camera looks where the look is, or still where it was up to
        // kCameraLagSteps steps ago (it eases after the look), or between.
        float lo = 0.0f, hi = 0.0f;
        int count = std::min(g_track.past_count + 1, kCameraLagSteps);
        for (int k = 0; k < count; k++)
        {
          float was = off(k == 0 ? g_track.start[i] : g_track.past[k - 1][i], start[i]);
          lo = std::min(lo, was);
          hi = std::max(hi, was);
        }
        float camera_off = off(camera[i], start[i]);
        float tolerance = kCameraTolerance + 0.1f * (hi - lo);
        clean = camera_off >= lo - tolerance && camera_off <= hi + tolerance;
        if (!clean)
        {
          why = i ? "yaw camera" : "pitch camera";
        }
      }
    }
    // A matinee of the level's story sequence plays (cutscene_skip.cpp): a
    // cutscene, whose camera may take the mouse's turn for a step before the
    // checks above see it. Some such matinees play in the background of a
    // level though: one under which the mouse turned look and camera alike
    // for kStoryFreeTurns steps is not taken for a cutscene.
    if (!ao2::skip::StoryMatineePlaying())
    {
      g_story_free_turns = 0;
    }
    else if (g_story_free_turns < kStoryFreeTurns)
    {
      g_story_free_turns = clean && turned ? g_story_free_turns + 1 : g_story_free_turns;
      game_steers = game_steers || g_story_free_turns < kStoryFreeTurns;
    }
    g_clean_steps = clean && !game_steers ? std::min(g_clean_steps + 1, kCleanSteps) : 0;
    bool was_steered = g_steered.load(std::memory_order_relaxed);
    g_steered.store(g_clean_steps < kCleanSteps, std::memory_order_relaxed);
    if (REXCVAR_GET(ao2_mouse_debug) && DebugLog() && (!clean || was_steered != (g_clean_steps < kCleanSteps)))
    {
      std::fprintf(DebugLog(), "look step %u %s%s%s look %.1f %.1f cam %.1f %.1f last %.1f %.1f -> %.1f %.1f%s\n", step,
                   clean ? "clean" : "not clean: ", clean ? "" : (why ? why : "?"), game_steers ? " (game steers)" : "",
                   start[0], start[1], camera[0], camera[1], g_track.start[0], g_track.start[1], g_track.end[0],
                   g_track.end[1], g_clean_steps < kCleanSteps ? " steered" : "");
      std::fflush(DebugLog());
    }
    if (follows)
    {
      for (int k = kCameraLagSteps - 1; k > 0; k--)
      {
        g_track.past[k][0] = g_track.past[k - 1][0];
        g_track.past[k][1] = g_track.past[k - 1][1];
      }
      g_track.past[0][0] = g_track.start[0];
      g_track.past[0][1] = g_track.start[1];
      g_track.past_count = std::min(g_track.past_count + 1, kCameraLagSteps);
    }
    g_track.controller = controller;
    g_track.step = step;
    g_track.has = has_camera;
    for (int i = 0; i < 2; i++)
    {
      g_track.start[i] = g_track.end[i] = start[i];
    }
  }

  // ... and its UpdateLookingAction is over.
  void NoteLookEnd(const uint8_t *base, uint32_t controller, uint32_t holder)
  {
    if (g_track.controller == controller)
    {
      g_track.end[0] = LoadF32(base, holder + kLookRotation);
      g_track.end[1] = LoadF32(base, holder + kLookRotation + 4);
    }
  }

  // Rotation units per mouse count at the camera's field of view.
  double UnitsPerCount(float fov)
  {
    return kDegreesPerCount * REXCVAR_GET(ao2_mouse_sensitivity) * kRotationUnitsPerDegree * ZoomScale(fov);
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
  double TurnUnits(const uint8_t *base, uint32_t controller)
  {
    return UnitsPerCount(CameraFov(base, controller));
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
    // The body turns after the look by about 128 units a step: room for it.
    constexpr float kSlack = 128.0f;
    float body = float(int32_t(ao2::guest::LoadU32(base, holder + kPawnRotation + 4)));
    float lead = std::remainder(LoadF32(base, holder + kLookRotation + 4) + float(in_flight) - body, 65536.0f);
    // Within the window only; never a turn the mouse did not make (a lead
    // already outside the window is the game's to bring back).
    double low = std::min(0.0, double(lo - kSlack - lead)), high = std::max(0.0, double(hi + kSlack - lead));
    g_dash_pending = std::clamp(g_dash_pending + turn, low, high);
    double take = g_dash_pending * (1.0 - std::exp(-std::clamp(dt, 0.0, 0.25) / kDashEase));
    g_dash_pending -= take;
    return take;
  }

  // A replayed turn code of a controller id for this lockstep frame (set,
  // not added: a frame's code may arrive more than once).
  void ReplayedTurn(const uint8_t *base, uint32_t controller_id, bool x, int code)
  {
    uint32_t controller = ControllerOf(base, controller_id);
    if (!controller)
    {
      return;
    }
    PendingTurn &p = g_pending[controller];
    uint32_t frame = ao2::coop::SyncFrame(base);
    if (p.frame != frame)
    {
      p = PendingTurn{frame, 0, 0};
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

  void InjectDelta(float dx, float dy)
  {
    std::lock_guard lock(g_mutex);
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
      // The finished record's turn is on its way (prediction).
      NoteSent(g_sent_yaw, g_sent_pitch);
      // A new record: carry what the old one could not represent.
      g_send_yaw -= DecodeTurn(g_sent_yaw);
      g_send_pitch -= DecodeTurn(g_sent_pitch);
      g_sent_yaw = g_sent_pitch = 0;
      g_send_frame = frame;
    }
    // Where this player's camera is not turned by UpdateLookingAction
    // (vehicles, turrets, cutscenes) the mouse stays on the right stick,
    // which is lockstep input as well.
    uint32_t controller = g_local_controller.load(std::memory_order_relaxed);
    if (!NativeActive() || !controller)
    {
      g_send_yaw = g_send_pitch = 0.0;
      return;
    }
    float dx, dy;
    TakeDelta(dx, dy);
    // Polls come at their own pace: the sprint's easing goes by the clock.
    static clock::time_point last_poll;
    auto now = clock::now();
    double poll_dt = std::chrono::duration<double>(now - last_poll).count();
    last_poll = now;
    double units = TurnUnits(base, controller);
    uint32_t holder = ao2::guest::LoadU32(base, controller + kHolder);
    double in_flight = g_send_yaw;
    for (const SentTurn &t : g_unapplied)
    {
      in_flight += DecodeTurn(t.yaw);
    }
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

  bool PredictedTurn(const uint8_t *base, uint32_t controller, uint32_t step, double alpha, bool interpolated,
                     float &pitch, float &yaw)
  {
    pitch = yaw = 0.0f;
    if (!REXCVAR_GET(ao2_mouse_aim) || !REXCVAR_GET(ao2_predict_camera) || !controller || !NativeActive())
    {
      g_predict_blend = 0.0;
      return false;
    }
    bool lockstep = ao2::coop::InNetworkGame(base);
    if (controller != (lockstep ? g_local_controller.load(std::memory_order_relaxed) : g_single_controller))
    {
      return false;
    }
    uint32_t holder = ao2::guest::LoadU32(base, controller + kHolder);
    if (!holder || ao2::guest::LoadU32(base, controller + kPawn) != holder)
    {
      g_predict_blend = 0.0;
      return false;
    }
    // A cutscene's camera is not the player's: the mouse must not turn it.
    // The game's cutscenes leave Controller.bCinematicMode clear and keep
    // the view target (the game's own AO2CameraActor), but the player's
    // camera looks where the character looks (within a few units) and a
    // cutscene camera does not: the camera's last view (PlayerCamera's
    // CameraCache.POV rotation, floats) far from the look rotation turns the
    // prediction off.
    uint32_t camera = ao2::guest::LoadU32(base, controller + kPlayerCamera);
    if (camera < 0x40000000 || camera >= 0x80000000 || (camera & 3))
    {
      return false;
    }
    constexpr float kMaxCameraOff = 4096.0f; // rotation units (22.5 degrees)
    for (uint32_t i = 0; i < 2; i++)
    {
      float off = std::remainder(LoadF32(base, camera + kCameraRotation + 4 * i) -
                                     LoadF32(base, holder + kLookRotation + 4 * i),
                                 65536.0f);
      if (!(std::fabs(off) <= kMaxCameraOff))
      {
        g_predict_blend = 0.0; // a cut: nothing to ease
        return false;
      }
    }
    // Where the game steers the look (NoteLookStart), and sprinting, where
    // the game cuts the turn (DashYawTurn) from its first step, the view
    // gets no turn. Online the turn is the input delay's worth of mouse
    // movement, so it eases out and back in rather than jumping.
    bool want = !g_steered.load(std::memory_order_relaxed) && !Dashing(base, controller);
    {
      auto now = clock::now();
      double dt = std::clamp(std::chrono::duration<double>(now - g_predict_blend_at).count(), 0.0, 0.1);
      g_predict_blend_at = now;
      double step_by = dt / kPredictEase;
      g_predict_blend = want ? std::min(1.0, g_predict_blend + step_by) : std::max(0.0, g_predict_blend - step_by);
    }
    if (g_predict_blend <= 0.0)
    {
      return false;
    }
    // Movement not taken yet, at this player's current zoom.
    float dx, dy;
    {
      std::lock_guard lock(g_mutex);
      bool stale = clock::now() - g_last_take > kStaleDelta;
      dx = stale ? 0.0f : g_dx;
      dy = stale ? 0.0f : g_dy;
    }
    bool invert = REXCVAR_GET(ao2_mouse_invert_y);
    double units = TurnUnits(base, controller);
    double ahead_yaw = dx * units;
    double ahead_pitch = (invert ? dy : -dy) * units;
    if (lockstep)
    {
      // This frame's turn (with what earlier codes could not carry) and the
      // finished frames' turns the replay has not reached.
      ahead_yaw += g_send_yaw;
      ahead_pitch += g_send_pitch;
      DropOldSent();
      for (const SentTurn &t : g_unapplied)
      {
        ahead_yaw += DecodeTurn(t.yaw);
        ahead_pitch += DecodeTurn(t.pitch);
      }
    }
    // The game keeps the look pitch within its limits; the prediction must
    // not look past them (it would spring back). The rotation holds all
    // turns applied so far.
    ahead_pitch = KeptPitch(LoadF32(base, holder + kLookRotation), float(ahead_pitch));
    // A view between the last two steps shows only alpha of the turn applied
    // on the last one.
    if (interpolated && g_applied_step == step && g_applied_controller == controller)
    {
      ahead_yaw += (1.0 - alpha) * g_applied_yaw;
      ahead_pitch += (1.0 - alpha) * g_applied_pitch;
    }
    double weight = g_predict_blend * g_predict_blend * (3.0 - 2.0 * g_predict_blend);
    yaw = float(ahead_yaw * weight);
    pitch = std::clamp(float(ahead_pitch * weight), -kMaxPitchStep, kMaxPitchStep);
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
    ReplayedTurn(base, controller_id, key == kKeyMouseX,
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
  if (ao2::coop::InNetworkGame(base))
  {
    // Online co-op: the turn this controller's player sent for this frame,
    // replayed identically on both machines (see the top of this file) -
    // whatever this machine's own settings are.
    bool local = takes && on_foot && REXCVAR_GET(ao2_mouse_aim);
    if (local)
    {
      g_local_controller.store(controller, std::memory_order_relaxed);
      g_native_seen.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);
      LearnPitchLimits(base, holder, LoadF32(base, holder + kLookRotation));
      NoteLookStart(base, controller, holder, Dashing(base, controller));
      NoteApplied(controller, 0.0f, 0.0f);
    }
    auto it = g_pending.find(controller);
    if (it != g_pending.end())
    {
      PendingTurn p = it->second;
      g_pending.erase(it);
      if (on_foot && p.frame == ao2::coop::SyncFrame(base) && (p.yaw || p.pitch))
      {
        uint32_t rotation = holder + kLookRotation;
        float pitch_step = std::clamp(float(DecodeTurn(p.pitch)), -kMaxPitchStep, kMaxPitchStep);
        float pitch = LoadF32(base, rotation);
        StoreF32(base, rotation + 4, LoadF32(base, rotation + 4) + float(DecodeTurn(p.yaw)));
        StoreF32(base, rotation, pitch + pitch_step);
        if (local)
        {
          NoteReplayed(p.yaw, p.pitch);
          NoteApplied(controller, float(DecodeTurn(p.yaw)), KeptPitch(pitch, pitch_step));
          NotePitchTurn(pitch, pitch_step);
        }
        if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
        {
          std::fprintf(DebugLog(), "apply frame=%u ctrl=%08X yaw=%d pitch=%d\n", p.frame, controller, p.yaw,
                       p.pitch);
          std::fflush(DebugLog());
        }
      }
    }
    __imp__sub_82467AC0(ctx, base);
    if (local)
    {
      NoteLookEnd(base, controller, holder);
    }
    return;
  }
  if (!REXCVAR_GET(ao2_mouse_aim) || !on_foot || !takes)
  {
    __imp__sub_82467AC0(ctx, base);
    return;
  }
  g_native_seen.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);

  float dx, dy;
  TakeDelta(dx, dy);
  uint32_t rotation = holder + kLookRotation;
  float pitch = LoadF32(base, rotation);
  float yaw = LoadF32(base, rotation + 4);
  LearnPitchLimits(base, holder, pitch);
  NoteLookStart(base, controller, holder, Dashing(base, controller));
  double units = TurnUnits(base, controller);
  double yaw_step = DashYawTurn(base, controller, holder, dx * units, ctx.f1.f64);
  if (yaw_step != 0.0 || dy != 0.0f)
  {
    bool invert = REXCVAR_GET(ao2_mouse_invert_y);
    float pitch_step = std::clamp(float((invert ? dy : -dy) * units), -kMaxPitchStep, kMaxPitchStep);
    StoreF32(base, rotation + 4, float(yaw + yaw_step));
    StoreF32(base, rotation, pitch + pitch_step);
    NoteApplied(controller, float(yaw_step), KeptPitch(pitch, pitch_step));
    NotePitchTurn(pitch, pitch_step);
  }
  else
  {
    NoteApplied(controller, 0.0f, 0.0f);
  }
  g_single_controller = controller;

  bool log = REXCVAR_GET(ao2_mouse_debug) && (dx != 0.0f || dy != 0.0f);
  double dt = ctx.f1.f64;
  __imp__sub_82467AC0(ctx, base);
  NoteLookEnd(base, controller, holder);
  if (REXCVAR_GET(ao2_mouse_debug) && DebugLog())
  {
    float camera[2] = {};
    CameraRotation(base, controller, camera);
    std::fprintf(DebugLog(), "step %u turn %.1f look %.1f %.1f -> %.1f %.1f cam %.1f %.1f pawn %d dash %d story %d ign %u/%u%s\n",
                 ao2::decouple::WorldStep(), dx * TurnUnits(base, controller), pitch, yaw,
                 LoadF32(base, rotation), LoadF32(base, rotation + 4), camera[0], camera[1],
                 int32_t(ao2::guest::LoadU32(base, holder + 256)),
                 Dashing(base, controller) ? 1 : 0, ao2::skip::StoryMatineePlaying() ? 1 : 0,
                 unsigned(base[controller + 1296]), unsigned(base[controller + 1297]),
                 g_steered.load(std::memory_order_relaxed) ? " steered" : "");
  }
  if (log && DebugLog())
  {
    std::fprintf(DebugLog(), "ctrl=%08X holder=%08X dt=%.4f mouse=(%.1f,%.1f) rot (%.1f,%.1f) -> (%.1f,%.1f,%.1f)\n",
                 controller, holder, dt, dx, dy, pitch, yaw, LoadF32(base, rotation), LoadF32(base, rotation + 4),
                 LoadF32(base, rotation + 8));
    std::fflush(DebugLog());
  }
}
