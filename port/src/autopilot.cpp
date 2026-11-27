// autopilot.cpp - Debug autopilot: the player runs along a route of points.
//
// The first game's port's autopilot (its aot/src/autopilot.cpp), cut down to
// moving: the 40th Day has no GPS ribbon to take a route from, so routes are
// recorded (tools/autopilot.py record) or written by hand.
//
// The route comes from the file autopilot.path in the working directory
// (read and removed within 0.25 s): one point "x y z" per line (world
// units, '#' starts a comment), in the order to run them; "x y z NAME" is an
// action point: that button (a b x y lb rb ls rs up down left right back, or
// the trigger lt / rt) is pressed once the player gets there, in the order of
// the file (a recording's presses); "x y z NAME R": within R units of it (an
// action with a small area; 80 by default). "x y z shoot TX TY TZ [N]": there
// the player stops, aims at the place (LT, the view on it through the sticks,
// from the camera's place) and fires N shots (3 by default). "x y z use ACTOR
// REQUEST": there the player stops, faces ACTOR (a level's trigger) and presses
// A now and then until the level took the context action REQUEST of that actor
// (AO2SeqEvent_CSAUsed: its TriggerCount), which may wait for the partner.
// "x y z clear R": there the player stays until no enemy is left within R
// units, going after those not in sight ("x y z hold R": without leaving the
// spot, looking at the nearest, for enemies above who are only in sight from afar); a line "clear R" alone does that where
// the player is, without a route.
//
// Fight (ao2_autopilot_fight): on the way, a living enemy (WorldInfo.PawnList:
// a controller of class AO2Bot on another team - civilians, JB and the partner
// are other classes - that has noticed someone: Controller.Enemy) that is on
// the screen and near stops the run: the player aims at it (LT, the sticks) and
// fires until it is dead, then goes on. "clear" takes those that have noticed
// nobody yet too. It fires only with the enemy under the crosshair
// (AO2PlayerController.PawnUnderCrosshair, the game's own trace, which stops at
// walls); one the view is on but something is in front of, or whose health does
// not go down, is left alone for a while. A line "follow"
// instead runs after the partner (the other player's pawn: online co-op,
// where both machines have both players); "stop" ends the run.
//
// Each frame the player's pawn (Controller.Pawn +528, Actor.Location +240)
// is projected on the route (searching forward from the last segment, the
// whole route after a jump such as a respawn) and the point
// ao2_autopilot_lookahead further along it is the target. The left stick
// points at it relative to the view (the camera's POV yaw, PlayerCamera +876
// -> +652, 65536 = full turn, yaw 0 = +X, +Y to its right), the right stick
// turns the view towards it. It is pad input, so in online co-op it goes
// through the lockstep like a real pad and needs nothing of its own there. A
// pawn that does not move for 2 s while the stick is pushed gets Y and
// A by turns. At the last point the player stands (A now and then) until the
// next route or "stop". Movies and cutscenes on the way are skipped as with
// Enter (cutscene_skip.cpp: online only movies, for both players).
// Log: autopilot.log ("arrived", "stuck" and a position line twice a second;
// tools/autopilot.py reads it).
//
// A line "# jump" splits the route into pieces: the level moved the player
// there (a cutscene). At the end of a piece the player stands until the game
// puts them near a later piece, which is then run.
//
// Recording (ao2_autopilot_record): while the autopilot is off, the player's
// way (a point every kRecordInterval when they moved kRecordStep) and where
// they pressed a button or a trigger (in control: not in a menu; Start is
// left out) go to
// autopilot_record.path in that format. Moved kRecordJump at once, it goes on
// with "# jump". A new pawn - a death and the respawn - takes the recording
// back to its point nearest to the new place (if one is near): only the way
// that worked stays.
#include "autopilot.h"

#include "console_cmd.h"
#include "coop.h"
#include "cutscene_skip.h"
#include "guest_call.h"
#include "log_files.h"
#include "mouse_aim.h"
#include "ue3_reflect.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <rex/cvar.h>

REXCVAR_DEFINE_DOUBLE(ao2_autopilot_lookahead, 100.0, "Debug",
                      "Autopilot: distance along the route to the point the player runs to (world units)");
REXCVAR_DEFINE_DOUBLE(ao2_autopilot_speed, 1.0, "Debug", "Autopilot: left stick deflection, 0..1");
REXCVAR_DEFINE_DOUBLE(ao2_autopilot_turn, 1.5, "Debug",
                      "Autopilot: right stick per radian of view error (0 = the view is not turned)");
REXCVAR_DEFINE_DOUBLE(ao2_autopilot_follow_distance, 400.0, "Debug",
                      "Autopilot following the partner: how close it keeps (world units)");
REXCVAR_DEFINE_BOOL(ao2_autopilot_record, false, "Debug",
                    "Autopilot: record the player's way and A / Y presses to autopilot_record.path "
                    "(tools/autopilot.py record)");
REXCVAR_DEFINE_BOOL(ao2_autopilot_skip_cutscenes, true, "Debug",
                    "Autopilot: skip movies and cutscenes on the way (as Enter / Space; online movies only)");
REXCVAR_DEFINE_BOOL(ao2_autopilot_fight, true, "Debug", "Autopilot: stops and shoots the enemies it sees");
REXCVAR_DEFINE_DOUBLE(ao2_autopilot_fight_radius, 500.0, "Debug",
                      "Autopilot: how far an enemy on the screen makes it stop and fight (world units)");

namespace
{
  using clock = std::chrono::steady_clock;
  using ao2::guest::LoadU32;

  constexpr uint32_t kControllerPawn = 528;    // Controller.Pawn
  constexpr uint32_t kControllerFlags = 544;   // Controller: bCinematicMode is bit 0x80
  constexpr uint32_t kCinematicMode = 0x80;
  constexpr uint32_t kActorLocation = 240;     // Actor.Location
  constexpr uint32_t kActorYaw = 256;          // Actor.Rotation (pitch, yaw, roll ints) at +252
  constexpr uint32_t kPlayerCamera = 876;      // PlayerController.PlayerCamera
  constexpr uint32_t kCameraYaw = 656;         // Camera.CameraCache.POV.Rotation (floats) at +652
  constexpr uint32_t kCameraPitch = 652;
  constexpr uint32_t kCameraLocation = 640;    // Camera.CameraCache.POV.Location
  constexpr uint16_t kButtonA = 0x1000;
  constexpr uint16_t kButtonY = 0x8000;
  // Action inputs: XINPUT buttons in the low 16 bits, then the triggers.
  constexpr uint32_t kLeftTrigger = 1u << 16, kRightTrigger = 1u << 17;
  struct InputName
  {
    const char *name;
    uint32_t input;
  };
  constexpr InputName kInputNames[] = {
      {"up", 0x0001},     {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008}, {"back", 0x0020},
      {"ls", 0x0040},     {"rs", 0x0080},   {"lb", 0x0100},   {"rb", 0x0200},    {"a", 0x1000},
      {"b", 0x2000},      {"x", 0x4000},    {"y", 0x8000},    {"lt", kLeftTrigger}, {"rt", kRightTrigger},
  };
  uint32_t InputOf(const std::string &name)
  {
    for (const InputName &n : kInputNames)
    {
      if (name == n.name)
      {
        return n.input;
      }
    }
    return 0;
  }
  const char *NameOf(uint32_t input)
  {
    for (const InputName &n : kInputNames)
    {
      if (input == n.input)
      {
        return n.name;
      }
    }
    return "?";
  }
  constexpr float kArrive = 60.0f;       // the last point counts as reached this close
  constexpr float kLost = 1500.0f;       // farther from the route ahead: search all of it
  constexpr float kSearchAhead = 800.0f; // how far along the route the player may have got since the last frame
  constexpr float kStuckMove = 40.0f;    // moved less than this in kStuckTime with the stick pushed
  constexpr auto kStuckTime = std::chrono::milliseconds(2000);
  constexpr float kStuckTurn = 0.35f;    // radians off the route: still turning, not stuck
  constexpr auto kPressTime = std::chrono::milliseconds(150);
  constexpr auto kActionHold = std::chrono::seconds(4); // after A: hands off while the action plays
  constexpr auto kBackOffTime = std::chrono::milliseconds(700);
  constexpr auto kPreciseTime = std::chrono::seconds(4);
  constexpr float kPreciseLookahead = 60.0f;

  struct Point
  {
    float x, y, z;
    bool jump = false; // the level moved the player here ("# jump" before it): no way from the point before
  };

  std::vector<Point> g_route;
  // Action points of the route, pressed in order (g_next_action).
  struct Action
  {
    Point at;
    uint32_t button; // inputs, as g_press_button
    size_t route_index; // points of the route before it
    float radius = 80.0f;
    int shots = 0;   // > 0: not a press but shots at `target`
    Point target{};
    std::string use_actor, use_request; // not a press but this context action
    std::vector<std::string> use_or;    // "A|B|C": B or C gone off (by the partner) does instead of A
    std::string console;                // not a press but this console command (what the bot cannot do itself)
    float clear = 0.0f;                 // > 0: not a press but "no enemies within this"
    bool hold = false;                  // "clear" without leaving the spot
    bool boost = false;                 // not a press but the partner's boost over a wall towards `target`
    bool exact = false;                 // not a press: right to this point, no cutting the corner (a hole in the floor)
  };
  std::vector<Action> g_actions;
  size_t g_next_action = 0;
  // The shots being fired (Action::shots).
  int g_shots_left = 0;
  Point g_shot_target{};
  bool g_shot_fired = false;
  clock::time_point g_aim_start, g_on_target_since, g_shot_until, g_next_shot;
  clock::time_point g_trigger_since, g_trigger_off_until;
  constexpr uint32_t kCameraFov = 664;      // Camera.CameraCache.POV.FOV
  constexpr float kPrecisionFov = 55.0f;    // the view is narrower in precision aim (70 -> 40)
  // LT pressed while the player could not aim yet (a lesson's camera) does not
  // start precision aim: it is let go and pressed again.
  constexpr auto kPrecisionWait = std::chrono::milliseconds(1500);
  constexpr auto kTriggerOff = std::chrono::milliseconds(300);
  constexpr auto kAimTimeout = std::chrono::seconds(30);
  constexpr auto kAimSettle = std::chrono::milliseconds(300);
  constexpr auto kShotHold = std::chrono::milliseconds(150);
  constexpr auto kShotGap = std::chrono::milliseconds(350);
  constexpr float kApproachFrom = 200.0f, kApproachSlow = 60.0f;
  constexpr float kAimTolerance = 0.005f; // radians
  // The context action being used (Action::use_actor).
  constexpr uint32_t kEventOriginator = 200;  // SequenceEvent.Originator
  constexpr uint32_t kEventTriggerCount = 224; // SequenceEvent.TriggerCount
  constexpr uint32_t kEventRequest = 308;     // AO2SeqEvent_CSAUsed.CSARequestData
  constexpr uint32_t kRequestIdentifier = 60; // TCCSARequestData.Identifier
  constexpr auto kUseTimeout = std::chrono::seconds(120);
  constexpr auto kUseInterval = std::chrono::seconds(2);
  constexpr float kUseFacing = 0.5f; // radians
  constexpr auto kUseNoFacing = std::chrono::seconds(5);
  constexpr uint32_t kEventEnabled = 236; // SequenceEvent.bEnabled, the top bit
  uint32_t g_use_event = 0;
  std::vector<uint32_t> g_use_or; // events of Action::use_or
  bool g_use_was_on = false;
  uint32_t g_use_count = 0;
  uint16_t g_use_button = kButtonA;
  constexpr float kUseGotNearer = 3.0f;
  constexpr auto kUseSideStepAfter = std::chrono::milliseconds(1500);
  constexpr auto kUseSideStep = std::chrono::milliseconds(700);
  constexpr int kUseSideSteps = 4; // then A from where he got to
  constexpr float kUseMovedUp = 25.0f; // on a ladder already (A from elsewhere took it)
  float g_use_nearest = 0, g_use_side = 1.0f, g_use_z = 0;
  int g_use_side_steps = 0;
  clock::time_point g_use_nearer_at, g_use_side_step_until;
  uint32_t g_route_world = 0;   // the WorldInfo the route started in
  float g_route_lookahead = 100.0f; // ao2_autopilot_lookahead, or the route's "lookahead N"
  bool g_boosting = false;
  bool g_lifting = false;
  Point g_boost_target{};
  float g_boost_z = 0;
  constexpr float kBoostRise = 30.0f;
  constexpr float kLiftClose = 30.0f;   // the partner on the player's hands: this close
  constexpr float kLiftUp = 15.0f;      // and this much higher
  constexpr auto kBoostTimeout = std::chrono::seconds(90);
  constexpr float kUseReach = 15.0f;
  constexpr float kUseMovedOn = 500.0f; // this far from the trigger: a scene took the player away
  constexpr std::chrono::seconds kPromptWait{3}, kMatineeWait{90};
  clock::time_point g_moved_at;
  constexpr std::chrono::seconds kChoiceWait{8}, kChoiceAgain{3};
  clock::time_point g_next_choice;
  clock::time_point g_prompt_since, g_prompt_press_until;
  float g_tick_z = 0; // the player's height this tick
  constexpr float kOtherFloor = 85.0f; // above a stair's rise (66), below a storey (100)
  clock::time_point g_use_start, g_use_next_press;
  // The fight.
  constexpr uint32_t kActorFlags = 112;       // Actor: bHidden is bit 0x40000000
  constexpr uint32_t kActorHidden = 0x40000000;
  constexpr uint32_t kActorWorldInfo = 152;   // Actor.WorldInfo
  constexpr uint32_t kActorRenderTime = 172;  // Actor.LastRenderTime
  constexpr uint32_t kWorldTime = 732;        // WorldInfo.TimeSeconds
  constexpr uint32_t kWorldPawnList = 928;    // WorldInfo.PawnList
  constexpr uint32_t kPawnController = 540;   // Pawn.Controller
  constexpr uint32_t kPawnNext = 544;         // Pawn.NextPawn
  constexpr uint32_t kPawnHealth = 772;       // Pawn.Health
  constexpr uint32_t kControllerPRI = 532;    // Controller.PlayerReplicationInfo
  constexpr uint32_t kPRITeam = 588;          // PlayerReplicationInfo.Team
  constexpr uint32_t kTeamIndex = 548;        // TeamInfo.TeamIndex
  constexpr uint32_t kControllerEnemy = 712;  // Controller.Enemy
  constexpr uint32_t kUnderCrosshairPawn = 3576;   // AO2PlayerController.PawnUnderCrosshair.Pawn
  constexpr uint32_t kUnderCrosshairActor = 3584;  // ... .ImpactInformation: its HitActor
  constexpr auto kBlockedTime = std::chrono::milliseconds(1500); // the view on it, something else under the crosshair
  constexpr auto kPickInterval = std::chrono::milliseconds(250);
  constexpr auto kNoDamageTime = std::chrono::seconds(8); // firing without its health going down: something is between
  constexpr auto kLeftAloneTime = std::chrono::seconds(10);
  // After a target out of reach the route goes on a while: many of them behind
  // cover must not keep the player turning on the spot.
  constexpr auto kWalkOnTime = std::chrono::seconds(6);
  std::chrono::steady_clock::time_point g_walk_until;
  constexpr auto kTargetUnseenTime = std::chrono::seconds(2); // keeps the target this long off the screen
  constexpr auto kBurst = std::chrono::milliseconds(300);
  constexpr auto kBurstGap = std::chrono::milliseconds(150);
  constexpr auto kClearTimeout = std::chrono::seconds(300);
  constexpr auto kHoldQuiet = std::chrono::seconds(6);  // "hold": nobody near for this long
  constexpr auto kHoldTimeout = std::chrono::seconds(120);
  constexpr float kOnScreenSeconds = 0.3f;  // LastRenderTime this recent
  constexpr float kFightClose = 400.0f;     // this near it counts even off the screen
  constexpr float kTargetHeight = 25.0f;    // above the pawn's middle: the chest
  constexpr float kTargetWidth = 25.0f;     // units either side counted as on target
  constexpr float kAimAtRange = 0.25f;      // radians: LT only once the view is this near (it slows the turning)
  struct LeftAlone
  {
    uint32_t pawn;
    clock::time_point until;
  };
  std::vector<LeftAlone> g_left_alone;
  uint32_t g_target = 0;
  int32_t g_target_health = 0;
  std::string g_target_name;
  clock::time_point g_next_pick, g_health_changed, g_target_seen, g_fight_on_target, g_burst_until, g_next_burst;
  clock::time_point g_fight_trigger, g_fight_trigger_off, g_fight_not_blocked;
  int g_kills = 0;
  int g_fight_shots = 0;
  uint32_t g_nearest_enemy = 0; // the nearest living enemy, in sight or not (as of the last pick)
  float g_clear_radius = 0.0f;  // > 0: "clear": staying until no enemy is within this
  clock::time_point g_clear_start, g_clear_seen;
  bool g_clear_hold = false;
  clock::time_point g_next_hold_log;
  bool g_follow = false;
  size_t g_seg = 0;
  clock::time_point g_next_file_check, g_next_log, g_next_skip, g_next_idle_a;
  clock::time_point g_stuck_since, g_press_until, g_hold_until, g_back_off_until, g_precise_until, g_last_stuck;
  float g_stuck_x = 0, g_stuck_y = 0, g_hold_x = 0, g_hold_y = 0, g_back_off_side = 1.0f;
  int g_stuck_presses = 0;
  uint32_t g_press_button = 0; // buttons, triggers (kLeftTrigger ...)

  std::atomic<bool> g_active{false};
  std::atomic<uint64_t> g_pad{0}; // lx ly rx ry (int16 each)
  std::atomic<uint16_t> g_buttons{0};
  std::atomic<uint16_t> g_triggers{0}; // LT << 8 | RT
  std::atomic<uint32_t> g_packet{0};
  std::atomic<uint32_t> g_player_held{0};    // the player's own inputs (buttons, triggers) at the last poll
  std::atomic<uint32_t> g_player_pressed{0}; // ... pressed since the recorder looked

  FILE *Log()
  {
    static FILE *f = ao2::OpenLogFile("autopilot.log");
    return f;
  }

  template <typename... Args>
  void Logf(const char *format, Args... args)
  {
    if (FILE *f = Log())
    {
      std::fprintf(f, format, args...);
      std::fflush(f);
    }
  }

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(LoadU32(base, addr));
  }

  void SetPad(float lx, float ly, float rx, float ry, uint16_t buttons, uint8_t lt = 0, uint8_t rt = 0)
  {
    auto axis = [](float v) { return uint64_t(uint16_t(int16_t(std::clamp(v, -1.0f, 1.0f) * 32767.0f))); };
    uint64_t pad = axis(lx) | axis(ly) << 16 | axis(rx) << 32 | axis(ry) << 48;
    uint16_t triggers = uint16_t(lt << 8 | rt);
    bool changed = g_pad.exchange(pad) != pad;
    changed |= g_buttons.exchange(buttons) != buttons;
    changed |= g_triggers.exchange(triggers) != triggers;
    if (changed)
    {
      g_packet.fetch_add(1);
    }
  }

  // This machine's player: the first local player's controller, online the
  // one of this machine's pad (both players have a local player on both).
  uint32_t MyController(const uint8_t *base)
  {
    uint32_t controller = ao2::coop::InNetworkGame(base) ? ao2::mouse::ThisMachinesController(base)
                                                         : ao2::guest::LocalController(base);
    return ao2::ue3::IsLive(base, controller) ? controller : 0;
  }

  // The partner's pawn: another local player's (online co-op), 0 if none.
  uint32_t PartnerPawn(const uint8_t *base, uint32_t mine)
  {
    uint32_t engine = LoadU32(base, ao2::guest::kEngine);
    uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
    int32_t count = players ? std::min(int32_t(LoadU32(base, engine + 824)), 4) : 0;
    for (int32_t i = 0; i < count; ++i)
    {
      uint32_t player = LoadU32(base, players + i * 4);
      uint32_t controller = player ? LoadU32(base, player + 64) : 0;
      if (controller && controller != mine && ao2::ue3::IsLive(base, controller))
      {
        if (uint32_t pawn = LoadU32(base, controller + kControllerPawn))
        {
          return pawn;
        }
      }
    }
    return 0;
  }

  // The view's yaw in radians: the camera's, else the controller's rotation.
  float ViewYaw(const uint8_t *base, uint32_t controller)
  {
    constexpr float kRadiansPerUnit = 6.2831853f / 65536.0f;
    if (uint32_t camera = LoadU32(base, controller + kPlayerCamera); camera && ao2::ue3::IsLive(base, camera))
    {
      return LoadF32(base, camera + kCameraYaw) * kRadiansPerUnit;
    }
    return float(int32_t(LoadU32(base, controller + kActorYaw))) * kRadiansPerUnit;
  }

  // The route is over. `end`: the autopilot too ("stop"); else it stays on -
  // standing - until the next route.
  void Stop(const char *why, bool end = true)
  {
    if (!g_route.empty() || g_follow || (end && g_active))
    {
      Logf("stop: %s\n", why);
    }
    g_route.clear();
    g_follow = false;
    g_clear_radius = 0.0f;
    g_target = 0;
    SetPad(0, 0, 0, 0, 0);
    if (end)
    {
      g_active = false;
    }
  }

  void ReadRouteFile()
  {
    std::ifstream f("autopilot.path");
    if (!f)
    {
      return;
    }
    std::vector<Point> route;
    std::vector<Action> actions;
    bool stop = false, follow = false;
    float clear = 0.0f;
    std::string line;
    bool jump = false;
    g_route_lookahead = float(REXCVAR_GET(ao2_autopilot_lookahead));
    while (std::getline(f, line))
    {
      jump |= line.rfind("# jump", 0) == 0 && !route.empty();
      line = line.substr(0, line.find('#'));
      std::istringstream in(line);
      Point p;
      std::string button;
      if (in >> p.x >> p.y >> p.z)
      {
        if (in >> button)
        {
          if (button == "clear" || button == "hold")
          {
            Action a{p, 0, route.size()};
            a.hold = button == "hold";
            if (in >> a.clear)
            {
              actions.push_back(a);
            }
          }
          else if (button == "exact")
          {
            Action a{p, 0, route.size()};
            a.radius = 25.0f;
            a.exact = true;
            actions.push_back(a);
          }
          else if (button == "use")
          {
            Action a{p, 0, route.size()};
            a.radius = 25.0f;
            if (in >> a.use_actor >> a.use_request)
            {
              for (size_t bar; (bar = a.use_actor.rfind('|')) != std::string::npos; a.use_actor.resize(bar))
              {
                a.use_or.push_back(a.use_actor.substr(bar + 1));
              }
              std::string other_button; // the prompt's button when it is not A
              if (in >> other_button)
              {
                a.button = InputOf(other_button);
              }
              actions.push_back(a);
            }
          }
          else if (button == "console")
          {
            Action a{p, 0, route.size()};
            a.radius = 60.0f;
            std::getline(in >> std::ws, a.console);
            actions.push_back(a);
          }
          else if (button == "boost")
          {
            Action a{p, 0, route.size()};
            a.radius = 25.0f;
            a.boost = true;
            if (in >> a.target.x >> a.target.y >> a.target.z)
            {
              actions.push_back(a);
            }
          }
          else if (button == "shoot")
          {
            Action a{p, 0, route.size()};
            a.radius = 20.0f;
            a.shots = 3;
            if (in >> a.target.x >> a.target.y >> a.target.z)
            {
              in >> a.shots;
              actions.push_back(a);
            }
          }
          else if (uint32_t b = InputOf(button))
          {
            Action a{p, b, route.size()};
            in >> a.radius;
            if (in.fail())
            {
              a.radius = 80.0f;
            }
            actions.push_back(a);
          }
        }
        else
        {
          p.jump = jump;
          jump = false;
          route.push_back(p);
        }
      }
      else if (line.find("stop") != std::string::npos)
      {
        stop = true;
      }
      else if (line.rfind("clear", 0) == 0)
      {
        std::istringstream(line.substr(5)) >> clear;
      }
      else if (line.rfind("lookahead", 0) == 0)
      {
        std::istringstream(line.substr(9)) >> g_route_lookahead;
      }
      else if (line.find("follow") != std::string::npos)
      {
        follow = true;
      }
    }
    f.close();
    std::remove("autopilot.path");
    if (stop || (!follow && clear <= 0.0f && route.size() < 2))
    {
      Stop(stop ? "autopilot.path: stop" : "autopilot.path: fewer than 2 points");
      return;
    }
    g_route = follow ? std::vector<Point>{} : std::move(route);
    g_actions = follow ? std::vector<Action>{} : std::move(actions);
    g_next_action = 0;
    g_shots_left = 0;
    g_use_event = 0;
    g_route_world = 0;
    g_boosting = g_lifting = false;
    g_clear_radius = clear;
    g_clear_hold = false;
    g_clear_start = g_clear_seen = clock::now();
    g_target = 0;
    g_kills = 0;
    g_follow = follow;
    g_seg = 0; // from the first point (callers send the route from where the player is)
    g_stuck_since = clock::now();
    g_stuck_presses = 0;
    g_active = true;
    if (follow)
    {
      Logf("follow: the partner\n");
    }
    else if (g_route.size() < 2)
    {
      g_route.clear();
      Logf("clear: enemies within %.0f\n", clear);
    }
    else
    {
      Logf("route: %zu points, %zu actions, (%.0f %.0f %.0f) -> (%.0f %.0f %.0f)\n", g_route.size(), g_actions.size(),
           g_route.front().x,
           g_route.front().y, g_route.front().z, g_route.back().x, g_route.back().y, g_route.back().z);
    }
  }

  struct AimStick
  {
    float x = 0.0f, y = 0.0f;
  };

  // Online the right stick carries the turn in the player's lockstep input.
  // Offline the camera can follow a direct correction to the look rotation.
  AimStick TurnView(const uint8_t *base, uint32_t controller, float yaw_error, float pitch_error)
  {
    if (ao2::coop::InNetworkGame(base))
    {
      const float gain = float(REXCVAR_GET(ao2_autopilot_turn));
      auto axis = [gain](float error) {
        constexpr float kDeadZone = 0.125f;
        constexpr float kMinDeflection = 16.0f / 127.0f; // first lockstep axis value above the dead zone
        if (gain <= 0.0f || std::fabs(error) <= kAimTolerance * 0.5f)
        {
          return 0.0f;
        }
        const float strength = std::min(std::fabs(error) * gain, 1.0f);
        return std::copysign(std::max(kMinDeflection, kDeadZone + (1.0f - kDeadZone) * strength), error);
      };
      return {axis(yaw_error), axis(pitch_error)};
    }
    constexpr uint32_t kLookHolder = 2444, kLookRotation = 4636; // floats: pitch, yaw, roll
    constexpr float kUnitsPerRadian = 65536.0f / 6.2831853f;
    constexpr float kPerFrame = 0.6f;
    uint32_t holder = LoadU32(base, controller + kLookHolder);
    if (!holder)
    {
      return {};
    }
    uint8_t *memory = const_cast<uint8_t *>(base);
    auto turn = [&](uint32_t address, float error) {
      float now = LoadF32(base, address);
      ao2::guest::StoreU32(memory, address, std::bit_cast<uint32_t>(now + error * kPerFrame * kUnitsPerRadian));
    };
    turn(holder + kLookRotation, pitch_error);
    turn(holder + kLookRotation + 4, yaw_error);
    return {};
  }


  // The shots of a "shoot" action: the player stands, aims (LT, the sticks turn
  // the view on the place) and fires once the view stays on it.
  void AimAndShoot(const uint8_t *base, uint32_t controller, clock::time_point now)
  {
    constexpr float kRadiansPerUnit = 6.2831853f / 65536.0f;
    constexpr float kPi = 3.14159265f;
    auto wrap = [&](float a) { return std::remainder(a, 2.0f * kPi); };
    uint32_t camera = LoadU32(base, controller + kPlayerCamera);
    if (!camera || !ao2::ue3::IsLive(base, camera) || now - g_aim_start > kAimTimeout)
    {
      Logf("shoot: gave up, %d shots left\n", g_shots_left);
      g_shots_left = 0;
      return;
    }
    float cx = LoadF32(base, camera + kCameraLocation), cy = LoadF32(base, camera + kCameraLocation + 4);
    float cz = LoadF32(base, camera + kCameraLocation + 8);
    float dx = g_shot_target.x - cx, dy = g_shot_target.y - cy, dz = g_shot_target.z - cz;
    float yaw_error = wrap(std::atan2(dy, dx) - LoadF32(base, camera + kCameraYaw) * kRadiansPerUnit);
    float pitch_error =
        wrap(std::atan2(dz, std::hypot(dx, dy)) - LoadF32(base, camera + kCameraPitch) * kRadiansPerUnit);
    bool precision = LoadF32(base, camera + kCameraFov) < kPrecisionFov;
    if (precision)
    {
      g_trigger_since = now;
    }
    else if (now - g_trigger_since > kPrecisionWait)
    {
      g_trigger_since = now + kTriggerOff;
      g_trigger_off_until = now + kTriggerOff;
      Logf("aim: no precision aim, LT again\n");
    }
    bool on_target = precision && std::fabs(yaw_error) < kAimTolerance && std::fabs(pitch_error) < kAimTolerance;
    if (!on_target)
    {
      g_on_target_since = now;
    }
    if (g_shot_fired && now >= g_shot_until)
    {
      g_shot_fired = false;
      g_next_shot = now + kShotGap;
      if (--g_shots_left == 0)
      {
        Logf("shoot: done\n");
        SetPad(0, 0, 0, 0, 0);
        return;
      }
    }
    if (!g_shot_fired && now >= g_next_shot && now - g_on_target_since >= kAimSettle)
    {
      g_shot_fired = true;
      g_shot_until = now + kShotHold;
      Logf("shoot: fire at (%.0f %.0f %.0f), %d left\n", g_shot_target.x, g_shot_target.y, g_shot_target.z,
           g_shots_left);
    }
    if (now >= g_next_log)
    {
      g_next_log = now + std::chrono::milliseconds(500);
      Logf("aim: camera (%.0f %.0f %.0f) yaw error %.1f pitch error %.1f deg\n", cx, cy, cz, yaw_error * 57.29578f,
           pitch_error * 57.29578f);
    }
    const AimStick aim = TurnView(base, controller, yaw_error, pitch_error);
    SetPad(0, 0, aim.x, aim.y, 0, now < g_trigger_off_until ? 0 : 255, g_shot_fired ? 255 : 0);
  }

  // The team of a pawn's controller, -1 if it has none (a civilian, a vehicle
  // nobody drives).
  int32_t TeamOf(const uint8_t *base, uint32_t controller)
  {
    uint32_t pri = controller ? LoadU32(base, controller + kControllerPRI) : 0;
    uint32_t team = pri ? LoadU32(base, pri + kPRITeam) : 0;
    return team ? int32_t(LoadU32(base, team + kTeamIndex)) : -1;
  }

  // Looks over the pawns: g_nearest_enemy, and g_target when there is none yet
  // (the nearest enemy on the screen within the radius, or very near).
  void PickTarget(const uint8_t *base, uint32_t controller, uint32_t pawn, float x, float y, clock::time_point now)
  {
    std::erase_if(g_left_alone, [&](const LeftAlone &l) { return now >= l.until; });
    uint32_t world = LoadU32(base, pawn + kActorWorldInfo);
    if (!world || !ao2::ue3::IsLive(base, world))
    {
      g_nearest_enemy = 0;
      return;
    }
    float time = LoadF32(base, world + kWorldTime);
    int32_t mine = TeamOf(base, controller);
    uint32_t bot_class = ao2::ue3::FindClass(base, "AO2Bot");
    uint32_t civilian_class = ao2::ue3::FindClass(base, "AO2AICivilianController"); // hostages: an AO2Bot, not an enemy
    uint32_t vehicle_class = ao2::ue3::FindClass(base, "Vehicle"); // a turret: shoot the man on it
    float radius = std::max(float(REXCVAR_GET(ao2_autopilot_fight_radius)), g_clear_radius);
    float nearest = INFINITY, best = INFINITY;
    uint32_t best_pawn = 0;
    g_nearest_enemy = 0;
    uint32_t p = LoadU32(base, world + kWorldPawnList);
    for (int i = 0; p && i < 256 && ao2::ue3::IsLive(base, p); ++i, p = LoadU32(base, p + kPawnNext))
    {
      uint32_t other = LoadU32(base, p + kPawnController);
      int32_t team = TeamOf(base, other);
      if (p == pawn || !other || !bot_class || !ao2::ue3::IsA(base, other, bot_class) ||
          (civilian_class && ao2::ue3::IsA(base, other, civilian_class)) ||
          (vehicle_class && ao2::ue3::IsA(base, p, vehicle_class)) || team < 0 || team == mine ||
          int32_t(LoadU32(base, p + kPawnHealth)) <= 0 || (LoadU32(base, p + kActorFlags) & kActorHidden))
      {
        continue;
      }
      float d = std::hypot(LoadF32(base, p + kActorLocation) - x, LoadF32(base, p + kActorLocation + 4) - y);
      if (d < nearest)
      {
        nearest = d, g_nearest_enemy = p;
      }
      if (p == g_target && time - LoadF32(base, p + kActorRenderTime) < kOnScreenSeconds)
      {
        g_target_seen = now;
      }
      bool left_alone = std::any_of(g_left_alone.begin(), g_left_alone.end(), [&](const LeftAlone &l) { return l.pawn == p; });
      bool on_screen = time - LoadF32(base, p + kActorRenderTime) < kOnScreenSeconds;
      bool noticed = g_clear_radius > 0.0f || LoadU32(base, other + kControllerEnemy);
      if (!left_alone && noticed && d < best && (d < kFightClose || (on_screen && d < radius)))
      {
        best = d, best_pawn = p;
      }
    }
    if (!g_target && best_pawn)
    {
      g_target = best_pawn;
      g_target_health = int32_t(LoadU32(base, best_pawn + kPawnHealth));
      g_target_name = ao2::ue3::ObjectName(base, best_pawn);
      g_health_changed = g_target_seen = g_fight_on_target = g_fight_trigger = g_fight_trigger_off =
          g_fight_not_blocked = now;
      g_fight_shots = 0;
      Logf("fight: target %s, %d health, %.0f units away\n", g_target_name.c_str(), g_target_health, best);
    }
  }

  // The fight's input. False when there is nobody to fight now.
  bool Fight(const uint8_t *base, uint32_t controller, uint32_t pawn, float x, float y, clock::time_point now)
  {
    if (now >= g_next_pick)
    {
      g_next_pick = now + kPickInterval;
      PickTarget(base, controller, pawn, x, y, now);
    }
    if (g_target)
    {
      int32_t health = ao2::ue3::IsLive(base, g_target) ? int32_t(LoadU32(base, g_target + kPawnHealth)) : 0;
      if (health <= 0)
      {
        Logf("fight: killed %s (%d so far)\n", g_target_name.c_str(), ++g_kills);
        g_target = 0;
        g_next_pick = now;
      }
      else if (now - g_health_changed > kNoDamageTime)
      {
        Logf("fight: %s takes no damage after %d bursts, left alone for now\n", g_target_name.c_str(), g_fight_shots);
        g_left_alone.push_back({g_target, now + kLeftAloneTime});
        g_walk_until = now + kWalkOnTime;
        g_target = 0;
      }
      else if (now - g_target_seen > kTargetUnseenTime &&
               std::hypot(LoadF32(base, g_target + kActorLocation) - x, LoadF32(base, g_target + kActorLocation + 4) - y) >
                   kFightClose)
      {
        Logf("fight: lost sight of %s\n", g_target_name.c_str());
        g_target = 0;
      }
      else if (health != g_target_health)
      {
        g_target_health = health;
        g_health_changed = now;
      }
    }
    uint32_t camera = LoadU32(base, controller + kPlayerCamera);
    if (!g_target || !camera || !ao2::ue3::IsLive(base, camera))
    {
      return false;
    }
    constexpr float kRadiansPerUnit = 6.2831853f / 65536.0f;
    auto wrap = [](float a) { return std::remainder(a, 6.2831853f); };
    float dx = LoadF32(base, g_target + kActorLocation) - LoadF32(base, camera + kCameraLocation);
    float dy = LoadF32(base, g_target + kActorLocation + 4) - LoadF32(base, camera + kCameraLocation + 4);
    float dz = LoadF32(base, g_target + kActorLocation + 8) + kTargetHeight - LoadF32(base, camera + kCameraLocation + 8);
    float distance = std::max(std::hypot(dx, dy), 1.0f);
    float yaw_error = wrap(std::atan2(dy, dx) - LoadF32(base, camera + kCameraYaw) * kRadiansPerUnit);
    float pitch_error = wrap(std::atan2(dz, distance) - LoadF32(base, camera + kCameraPitch) * kRadiansPerUnit);
    bool near_view = std::fabs(yaw_error) < kAimAtRange;
    bool precision = LoadF32(base, camera + kCameraFov) < kPrecisionFov;
    if (precision || !near_view)
    {
      g_fight_trigger = now;
    }
    else if (now - g_fight_trigger > kPrecisionWait)
    {
      g_fight_trigger = now + kTriggerOff;
      g_fight_trigger_off = now + kTriggerOff;
    }
    float tolerance = std::atan2(kTargetWidth, distance);
    bool view_on_it = precision && std::fabs(yaw_error) < tolerance && std::fabs(pitch_error) < tolerance;
    // Only what the game's own trace says is under the crosshair is shot at.
    uint32_t under = LoadU32(base, controller + kUnderCrosshairPawn);
    uint32_t hit = LoadU32(base, controller + kUnderCrosshairActor);
    bool clear_shot = precision && (under == g_target || hit == g_target);
    if (clear_shot || !view_on_it)
    {
      g_fight_not_blocked = now;
    }
    else if (now - g_fight_not_blocked > kBlockedTime)
    {
      Logf("fight: %s is behind %s, left alone for now\n", g_target_name.c_str(),
           hit && ao2::ue3::IsLive(base, hit) ? ao2::ue3::ObjectName(base, hit).c_str() : "nothing");
      g_left_alone.push_back({g_target, now + kLeftAloneTime});
      g_walk_until = now + kWalkOnTime;
      g_target = 0;
      g_burst_until = now;
      SetPad(0, 0, 0, 0, 0);
      return true;
    }
    if (now >= g_next_burst && clear_shot)
    {
      g_burst_until = now + kBurst;
      g_next_burst = g_burst_until + kBurstGap;
      ++g_fight_shots;
    }
    if (!clear_shot && now < g_burst_until)
    {
      g_burst_until = now; // it stepped behind something
    }
    if (now >= g_next_log)
    {
      g_next_log = now + std::chrono::milliseconds(500);
      Logf("fight: %s %d health, %.0f away, yaw error %.1f pitch error %.1f deg%s%s\n", g_target_name.c_str(),
           g_target_health, distance, yaw_error * 57.29578f, pitch_error * 57.29578f, precision ? ", aiming" : "",
           clear_shot ? ", under the crosshair" : "");
    }
    const AimStick aim = TurnView(base, controller, yaw_error, pitch_error);
    SetPad(0, 0, aim.x, aim.y, 0, near_view && now >= g_fight_trigger_off ? 255 : 0,
           now < g_burst_until ? 255 : 0);
    return true;
  }

  // "clear": nobody to shoot now; goes after the nearest enemy, or is done.
  void ClearStep(const uint8_t *base, uint32_t controller, float x, float y, clock::time_point now)
  {
    bool near = false;
    if (g_nearest_enemy && ao2::ue3::IsLive(base, g_nearest_enemy) &&
        int32_t(LoadU32(base, g_nearest_enemy + kPawnHealth)) > 0)
    {
      near = std::hypot(LoadF32(base, g_nearest_enemy + kActorLocation) - x,
                        LoadF32(base, g_nearest_enemy + kActorLocation + 4) - y) < g_clear_radius;
    }
    if (near)
    {
      g_clear_seen = now;
    }
    if ((g_clear_hold ? now - g_clear_seen > kHoldQuiet : !near) || now - g_clear_start > (g_clear_hold ? kHoldTimeout : kClearTimeout))
    {
      Logf(near ? "clear: gave up, %d killed\n" : "clear: done, %d killed\n", g_kills);
      g_clear_radius = 0.0f;
      SetPad(0, 0, 0, 0, 0);
      return;
    }
    if (!near)
    {
      SetPad(0, 0, 0, 0, 0);
      return;
    }
    float dx = LoadF32(base, g_nearest_enemy + kActorLocation) - x;
    float dy = LoadF32(base, g_nearest_enemy + kActorLocation + 4) - y;
    float yaw = ViewYaw(base, controller);
    float length = std::max(std::hypot(dx, dy), 1.0f);
    dx /= length, dy /= length;
    float forward = dx * std::cos(yaw) + dy * std::sin(yaw);
    float right = -dx * std::sin(yaw) + dy * std::cos(yaw);
    if (now >= g_next_log)
    {
      g_next_log = now + std::chrono::seconds(2);
      Logf("clear: going after %s, %.0f away\n", ao2::ue3::ObjectName(base, g_nearest_enemy).c_str(), length);
    }
    float turn = std::clamp(std::atan2(right, forward) * 1.5f, -1.0f, 1.0f);
    if (g_clear_hold)
    {
      SetPad(0, 0, turn, 0, 0);
      return;
    }
    SetPad(right, forward, turn, 0, 0);
  }

  // The level's event of the context action `request` of the actor named
  // `actor`, 0 if none. One scan of every object.
  uint32_t FindUseEvent(const uint8_t *base, const std::string &actor, const std::string &request)
  {
    uint32_t cls = ao2::ue3::FindClass(base, "AO2SeqEvent_CSAUsed");
    uint32_t count = ao2::ue3::ObjectCount(base);
    uint32_t found = 0;
    for (uint32_t i = 0; cls && i < count; ++i)
    {
      uint32_t object = ao2::ue3::ObjectAt(base, i);
      if (!object || !ao2::ue3::IsA(base, object, cls))
      {
        continue;
      }
      uint32_t originator = LoadU32(base, object + kEventOriginator);
      uint32_t data = LoadU32(base, object + kEventRequest);
      if (originator && data && ao2::ue3::ObjectName(base, originator) == actor &&
          ao2::ue3::Name(base, LoadU32(base, data + kRequestIdentifier)) == request)
      {
        // One door has an event each for players, NPCs...: the one that is on.
        if (LoadU32(base, object + kEventEnabled) >> 31)
        {
          return object;
        }
        found = object;
      }
    }
    return found;
  }

  // The context action of a "use" action: the player stands, faces the actor
  // and presses A now and then until the level's event went off.
  void UseAction(const uint8_t *base, uint32_t controller, float x, float y, float z, clock::time_point now)
  {
    if (!ao2::ue3::IsLive(base, g_use_event) || now - g_use_start > kUseTimeout)
    {
      // What the route needs has not happened: the rest of it would not count.
      Logf("use: gave up\n");
      g_use_event = 0;
      Stop("use gave up");
      return;
    }
    // The door's scene may put the player far on (02_033); what is left of the route is behind him.
    uint32_t origin = LoadU32(base, g_use_event + kEventOriginator);
    if (std::hypot(LoadF32(base, origin + kActorLocation) - x, LoadF32(base, origin + kActorLocation + 4) - y) > kUseMovedOn)
    {
      Logf("use: done, the level moved the player on\n");
      g_use_event = 0;
      if (g_next_action >= g_actions.size())
      {
        Logf("arrived at (%.0f %.0f %.0f), moved on by the level\n", x, y, z);
        Stop("arrived", false);
      }
      return;
    }
    // Switched off once the level took it through another event (the van in 02_05 has one for each player).
    bool on = LoadU32(base, g_use_event + kEventEnabled) >> 31;
    bool switched_off = g_use_was_on && !on;
    g_use_was_on = on;
    // Off and gone off before the bot got here: the partner took this one of a pair.
    bool taken_before = !on && g_use_count > 0;
    for (uint32_t other : g_use_or)
    {
      taken_before = taken_before || (!on && ao2::ue3::IsLive(base, other) && LoadU32(base, other + kEventTriggerCount) > 0);
    }
    if (LoadU32(base, g_use_event + kEventTriggerCount) != g_use_count || std::fabs(z - g_use_z) > kUseMovedUp ||
        switched_off || taken_before)
    {
      Logf("use: done\n");
      g_use_event = 0;
      g_hold_until = now + kActionHold; // the action plays; other input may cancel it
      g_hold_x = x, g_hold_y = y;
      SetPad(0, 0, 0, 0, 0);
      return;
    }
    uint32_t actor = LoadU32(base, g_use_event + kEventOriginator);
    float dx = LoadF32(base, actor + kActorLocation) - x, dy = LoadF32(base, actor + kActorLocation + 4) - y;
    float error = std::remainder(std::atan2(dy, dx) - ViewYaw(base, controller), 6.2831853f);
    // In a scene with a choice the camera is the scene's: nothing to face.
    bool scene = ao2::skip::StoryMatineePlaying();
    // Right at the trigger its centre says nothing of where the thing is: the
    // player came walking at it, and looks at it already.
    float away = std::hypot(dx, dy);
    // Unless a fight on the way left him looking elsewhere: then A does nothing there.
    bool facing = scene || (away < kUseReach + 10.0f && now - g_use_start < kUseNoFacing) || std::fabs(error) < kUseFacing;
    // Something in the way of the trigger: a step aside and back. A pressed far
    // from anything to use only makes the player take cover at the nearest wall,
    // so it waits until he is near, or can get no nearer (a wide trigger's centre).
    if (away < g_use_nearest - kUseGotNearer)
    {
      g_use_nearest = away;
      g_use_nearer_at = now;
    }
    bool walking = !scene && away > kUseReach;
    if (walking && now - g_use_nearer_at > kUseSideStepAfter && now >= g_use_side_step_until)
    {
      g_use_side_step_until = now + kUseSideStep;
      g_use_side = -g_use_side;
      g_use_side_steps++;
      Logf("use: in the way, %.0f units from it, side step\n", away);
      g_use_nearer_at = now;
    }
    if (now < g_use_side_step_until)
    {
      SetPad(g_use_side, -0.5f, 0, 0, 0);
      return;
    }
    if (facing && now >= g_use_next_press && (scene || away < kUseReach + 30.0f || g_use_side_steps >= kUseSideSteps))
    {
      g_use_next_press = now + kUseInterval;
      g_press_until = now + kPressTime;
      Logf("use: A, %.0f units from it\n", away);
    }
    // A route point may be short of the trigger: on towards it.
    float forward = facing && walking ? (away > kUseReach + 30.0f ? 1.0f : 0.4f) : 0.0f;
    const AimStick aim = facing ? AimStick{} : TurnView(base, controller, error, 0.0f);
    SetPad(0, forward, aim.x, aim.y, now < g_press_until ? g_use_button : uint16_t(0));
  }

  // A turret (a Vehicle pawn) within A's reach.
  bool TurretNear(const uint8_t *base, uint32_t pawn, float x, float y)
  {
    constexpr float kTurretReach = 150.0f;
    uint32_t vehicle_class = ao2::ue3::FindClass(base, "Vehicle");
    uint32_t world = LoadU32(base, pawn + kActorWorldInfo);
    uint32_t p = vehicle_class && ao2::ue3::IsLive(base, world) ? LoadU32(base, world + kWorldPawnList) : 0;
    for (int i = 0; p && i < 256 && ao2::ue3::IsLive(base, p); ++i, p = LoadU32(base, p + kPawnNext))
    {
      if (ao2::ue3::IsA(base, p, vehicle_class) &&
          std::hypot(LoadF32(base, p + kActorLocation) - x, LoadF32(base, p + kActorLocation + 4) - y) < kTurretReach)
      {
        return true;
      }
    }
    return false;
  }

  // The partner: a living pawn of the player's team.
  uint32_t PartnerPawn(const uint8_t *base, uint32_t controller, uint32_t pawn)
  {
    uint32_t world = LoadU32(base, pawn + kActorWorldInfo);
    int32_t mine = TeamOf(base, controller);
    uint32_t p = ao2::ue3::IsLive(base, world) ? LoadU32(base, world + kWorldPawnList) : 0;
    for (int i = 0; p && i < 256 && ao2::ue3::IsLive(base, p); ++i, p = LoadU32(base, p + kPawnNext))
    {
      uint32_t other = LoadU32(base, p + kPawnController);
      if (p != pawn && other && TeamOf(base, other) == mine && int32_t(LoadU32(base, p + kPawnHealth)) > 0)
      {
        return p;
      }
    }
    return 0;
  }

  // The boost over a wall ("Подсадка"): the player looks at the wall and presses
  // A now and then. The partner comes and steps on his hands; the stick pushed up
  // raises him over the wall, and he goes on to open the way from the other side
  // (or, where the player is the one lifted, the player rises). Done then.
  void BoostAction(const uint8_t *base, uint32_t controller, uint32_t pawn, float x, float y, float z,
                   clock::time_point now)
  {
    uint32_t partner = PartnerPawn(base, controller, pawn);
    float partner_away = INFINITY, partner_up = 0;
    if (partner)
    {
      partner_away = std::hypot(LoadF32(base, partner + kActorLocation) - x, LoadF32(base, partner + kActorLocation + 4) - y);
      partner_up = LoadF32(base, partner + kActorLocation + 8) - z;
    }
    if (!g_lifting && partner_away < kLiftClose && partner_up > kLiftUp)
    {
      Logf("boost: the partner is on the hands, up\n");
      g_lifting = true;
    }
    if (z - g_boost_z > kBoostRise || (g_lifting && partner_away > kLiftClose))
    {
      Logf("boost: done\n");
      g_boosting = g_lifting = false;
      g_hold_until = now + kActionHold;
      g_hold_x = x, g_hold_y = y;
      SetPad(0, 0, 0, 0, 0);
      return;
    }
    if (g_lifting)
    {
      SetPad(0, 1.0f, 0, 0, 0);
      return;
    }
    if (now - g_use_start > kBoostTimeout)
    {
      Logf("boost: gave up\n");
      g_boosting = g_lifting = false;
      return;
    }
    float error = std::remainder(std::atan2(g_boost_target.y - y, g_boost_target.x - x) - ViewYaw(base, controller),
                                 6.2831853f);
    bool facing = std::fabs(error) < kUseFacing;
    if (facing && now >= g_use_next_press)
    {
      g_use_next_press = now + kUseInterval;
      g_press_until = now + kPressTime;
      Logf("boost: A\n");
    }
    const AimStick aim = facing ? AimStick{} : TurnView(base, controller, error, 0.0f);
    SetPad(0, 0, aim.x, aim.y, now < g_press_until ? kButtonA : uint16_t(0));
  }

  // Squared 2D distance from (x, y) to segment i, and where on it (0..1).
  float SegmentDistance(size_t i, float x, float y, float &t)
  {
    const Point &a = g_route[i], &b = g_route[i + 1];
    float dx = b.x - a.x, dy = b.y - a.y;
    float len2 = dx * dx + dy * dy;
    t = len2 > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    float px = a.x + dx * t - x, py = a.y + dy * t - y;
    return px * px + py * py;
  }

  size_t Nearest(size_t from, size_t to, float x, float y, float &t, float &d2)
  {
    size_t best = from;
    d2 = INFINITY;
    for (size_t i = from; i < to; ++i)
    {
      if (g_route[i + 1].jump)
      {
        continue; // between two pieces: no way there
      }
      float ti, di = SegmentDistance(i, x, y, ti);
      // A roof over a walkway: right above it on the map, but no way there.
      float route_z = g_route[i].z + (g_route[i + 1].z - g_route[i].z) * ti;
      if (di < d2 && (g_route[i].z == 0 || std::fabs(route_z - g_tick_z) < kOtherFloor))
      {
        d2 = di, best = i, t = ti;
      }
    }
    return best;
  }

  // The last point of the piece segment `i` is in.
  size_t PieceEnd(size_t i)
  {
    size_t e = i + 1;
    while (e + 1 < g_route.size() && !g_route[e + 1].jump)
    {
      ++e;
    }
    return e;
  }

  enum class Along
  {
    kRun,       // tx, ty: where to run
    kPieceEnd,  // at the end of a piece: wait for the level to move the player
    kArrived,   // at the end of the route
  };

  // Where (x, y) is on the route (g_seg: ahead of the last segment, or
  // anywhere when far off) and the point `ahead` further along it, up to the
  // end of its piece.
  Along RouteTarget(float x, float y, float ahead, float &tx, float &ty, float &to_end, float &d2)
  {
    size_t segments = g_route.size() - 1;
    float t = 0;
    // Ahead only up to kSearchAhead along the route: a route that comes back
    // past its start (a loop) must not count as done at once.
    size_t to = g_seg + 1;
    for (float along = 0; to < segments && along < kSearchAhead && !g_route[to].jump; ++to)
    {
      along += std::hypot(g_route[to].x - g_route[to - 1].x, g_route[to].y - g_route[to - 1].y);
    }
    size_t seg = Nearest(g_seg, std::min(segments, to), x, y, t, d2);
    if (d2 < kLost * kLost)
    {
      g_seg = seg;
    }
    else if (float tl, dl; seg = Nearest(0, segments, x, y, tl, dl), dl != INFINITY)
    {
      g_seg = seg, t = tl, d2 = dl;
    }
    // On the last segment of a piece: the level may have moved the player to
    // a later piece (not always far).
    if (size_t e = PieceEnd(g_seg); e != segments && g_seg + 1 == e)
    {
      float tg, dg;
      size_t sg = Nearest(0, segments, x, y, tg, dg);
      if (dg + 1.0f < d2)
      {
        g_seg = sg, t = tg, d2 = dg;
      }
    }
    size_t end = PieceEnd(g_seg);
    const Point &last = g_route[end];
    to_end = std::hypot(last.x - x, last.y - y);
    if (g_seg == end - 1 && to_end < kArrive)
    {
      return end == segments ? Along::kArrived : Along::kPieceEnd;
    }
    size_t i = g_seg;
    tx = g_route[i].x + (g_route[i + 1].x - g_route[i].x) * t;
    ty = g_route[i].y + (g_route[i + 1].y - g_route[i].y) * t;
    while (ahead > 0)
    {
      float sx = g_route[i + 1].x - tx, sy = g_route[i + 1].y - ty;
      float len = std::hypot(sx, sy);
      if (len >= ahead)
      {
        tx += sx * ahead / len, ty += sy * ahead / len;
        break;
      }
      ahead -= len;
      tx = g_route[i + 1].x, ty = g_route[i + 1].y;
      if (++i >= end)
      {
        break;
      }
    }
    return Along::kRun;
  }

  // The pad with the pressed input (g_press_button while g_press_until).
  void PressPad(clock::time_point now, float lx, float ly, float rx)
  {
    uint32_t in = now < g_press_until ? g_press_button : 0;
    SetPad(lx, ly, rx, 0, uint16_t(in), in & kLeftTrigger ? 255 : 0, in & kRightTrigger ? 255 : 0);
  }

  // Standing: A now and then (the end of a route is often where the level
  // wants an action: boost the partner, open a door).
  void Stand(clock::time_point now)
  {
    if (now >= g_next_idle_a && now >= g_hold_until)
    {
      g_next_idle_a = now + std::chrono::seconds(12);
      g_press_until = now + kPressTime;
      g_press_button = kButtonA;
    }
    PressPad(now, 0, 0, 0);
  }
  // ---- Recording (ao2_autopilot_record).
  constexpr auto kRecordInterval = std::chrono::milliseconds(250);
  constexpr float kRecordStep = 50.0f;
  constexpr float kRecordJump = 800.0f; // moved this far in one interval: the level moved the player
  uint32_t g_recorded_pawn = 0;
  struct Recorded
  {
    Point at;
    uint32_t press; // 0 = a point of the way, else an input pressed there
    bool jump;      // "# jump" before it
  };
  std::vector<Recorded> g_recorded;
  clock::time_point g_next_record;

  void WriteRecording()
  {
    FILE *f = std::fopen("autopilot_record.path.tmp", "w");
    if (!f)
    {
      return;
    }
    std::fprintf(f, "# recorded with ao2_autopilot_record: the way; \"x y z NAME\" = a press there\n");
    for (const Recorded &r : g_recorded)
    {
      if (r.jump)
      {
        std::fprintf(f, "# jump\n");
      }
      if (r.press)
      {
        std::fprintf(f, "%.1f %.1f %.1f %s\n", r.at.x, r.at.y, r.at.z, NameOf(r.press));
      }
      else
      {
        std::fprintf(f, "%.1f %.1f %.1f\n", r.at.x, r.at.y, r.at.z);
      }
    }
    std::fclose(f);
    std::remove("autopilot_record.path");
    std::rename("autopilot_record.path.tmp", "autopilot_record.path");
  }

  void Record(const uint8_t *base, clock::time_point now)
  {
    uint32_t pressed = g_player_pressed.exchange(0);
    if (now < g_next_record && !pressed)
    {
      return;
    }
    g_next_record = now + kRecordInterval;
    uint32_t controller = MyController(base);
    uint32_t pawn = controller ? LoadU32(base, controller + kControllerPawn) : 0;
    if (!pawn || (LoadU32(base, controller + kControllerFlags) & kCinematicMode))
    {
      return;
    }
    // Presses in a menu or a pause are not the level's actions.
    if (!ao2::mouse::PlayerInControl())
    {
      pressed = 0;
    }
    bool respawned = g_recorded_pawn && pawn != g_recorded_pawn;
    g_recorded_pawn = pawn;
    Point p{LoadF32(base, pawn + kActorLocation), LoadF32(base, pawn + kActorLocation + 4),
            LoadF32(base, pawn + kActorLocation + 8)};
    auto d = [&](const Point &a) { return std::hypot(a.x - p.x, a.y - p.y); };
    bool changed = false;
    // The last point of the way (not a press).
    const Recorded *last = nullptr;
    for (auto it = g_recorded.rbegin(); it != g_recorded.rend() && !last; ++it)
    {
      last = it->press ? nullptr : &*it;
    }
    if (last && respawned)
    {
      // A death: back to the recorded point nearest to the respawn place.
      size_t best = SIZE_MAX;
      float best_d = 1500.0f;
      for (size_t i = 0; i < g_recorded.size(); ++i)
      {
        if (d(g_recorded[i].at) < best_d)
        {
          best_d = d(g_recorded[i].at), best = i;
        }
      }
      if (best != SIZE_MAX)
      {
        Logf("record: respawn at (%.0f %.0f %.0f): back to point %zu of %zu\n", p.x, p.y, p.z, best,
             g_recorded.size());
        g_recorded.resize(best + 1);
      }
      else
      {
        Logf("record: respawn at (%.0f %.0f %.0f), far from the way: a jump\n", p.x, p.y, p.z);
        g_recorded.push_back({p, 0, true});
      }
      changed = true;
    }
    else if (last && d(last->at) > kRecordJump)
    {
      Logf("record: moved to (%.0f %.0f %.0f) at once: a jump\n", p.x, p.y, p.z);
      g_recorded.push_back({p, 0, true});
      changed = true;
    }
    else if (!last || d(last->at) >= kRecordStep)
    {
      g_recorded.push_back({p, 0, false});
      changed = true;
    }
    for (const InputName &n : kInputNames)
    {
      if (pressed & n.input)
      {
        g_recorded.push_back({p, n.input, false});
        Logf("record: %s at (%.0f %.0f %.0f)\n", n.name, p.x, p.y, p.z);
        changed = true;
      }
    }
    if (changed)
    {
      WriteRecording();
    }
  }
} // namespace

namespace ao2::autopilot
{
  void Tick(PPCContext &, uint8_t *base)
  {
    auto now = clock::now();
    if (now >= g_next_file_check)
    {
      g_next_file_check = now + std::chrono::milliseconds(250);
      ReadRouteFile();
    }
    if (!g_active.load(std::memory_order_relaxed))
    {
      if (REXCVAR_GET(ao2_autopilot_record))
      {
        Record(base, now);
      }
      return;
    }
    uint32_t controller = MyController(base);
    uint32_t pawn = controller ? LoadU32(base, controller + kControllerPawn) : 0;
    bool cutscene = ao2::skip::MoviePlaying() || (controller && LoadU32(base, controller + kControllerFlags) & kCinematicMode);
    // Not in control (a menu, a pause, a prompt over the level, the level not
    // started yet): any button would go to the menu.
    if (!pawn || cutscene || !ao2::mouse::PlayerInControl())
    {
      SetPad(0, 0, 0, 0, 0); // loading, dead, in a menu, a movie or cutscene: wait
      g_stuck_since = now;
      // A prompt over the level (a lesson with OK) waits for its button.
      if (pawn && !cutscene && now >= g_prompt_since + kPromptWait)
      {
        g_prompt_since = now;
        g_prompt_press_until = now + kPressTime;
        Logf("prompt: A\n");
      }
      if (now < g_prompt_press_until)
      {
        SetPad(0, 0, 0, 0, kButtonA);
      }
      if (!cutscene && now >= g_next_log)
      {
        g_next_log = now + std::chrono::seconds(2);
        Logf("waiting: %s\n", pawn ? "the player is not in control (a menu, a pause)" : "no pawn");
      }
      if (cutscene && REXCVAR_GET(ao2_autopilot_skip_cutscenes) && now >= g_next_skip)
      {
        g_next_skip = now + std::chrono::seconds(1);
        Logf("cutscene: skip\n");
        ao2::skip::Request();
      }
      return;
    }
    g_prompt_since = now;
    float x = LoadF32(base, pawn + kActorLocation), y = LoadF32(base, pawn + kActorLocation + 4);
    float z = LoadF32(base, pawn + kActorLocation + 8);

    // The route's level is left behind (the end of a chapter): the route is done.
    uint32_t world = LoadU32(base, pawn + kActorWorldInfo);
    if (!g_route.empty() && g_route_world && world != g_route_world)
    {
      Logf("arrived at (%.0f %.0f %.0f), a new level\n", x, y, z);
      Stop("arrived", false);
      return;
    }
    g_route_world = world;

    // A fight comes before everything but an action that is playing.
    if ((REXCVAR_GET(ao2_autopilot_fight) || g_clear_radius > 0.0f) && now >= g_hold_until && !g_lifting &&
        (now >= g_walk_until || g_clear_radius > 0.0f) && Fight(base, controller, pawn, x, y, now))
    {
      if (g_clear_hold && g_clear_radius > 0.0f && now >= g_next_hold_log)
      {
        g_next_hold_log = now + std::chrono::seconds(5);
        Logf("clear: holding, %d killed\n", g_kills);
      }
      g_stuck_since = now;
      g_stuck_x = x, g_stuck_y = y;
      return;
    }
    if (g_clear_radius > 0.0f)
    {
      g_stuck_since = now;
      g_stuck_x = x, g_stuck_y = y;
      ClearStep(base, controller, x, y, now);
      return;
    }
    if (g_shots_left > 0)
    {
      g_stuck_since = now;
      g_stuck_x = x, g_stuck_y = y;
      AimAndShoot(base, controller, now);
      return;
    }
    if (g_boosting)
    {
      g_stuck_since = now;
      g_stuck_x = x, g_stuck_y = y;
      BoostAction(base, controller, pawn, x, y, z, now);
      return;
    }
    if (g_use_event)
    {
      g_stuck_since = now;
      g_stuck_x = x, g_stuck_y = y;
      UseAction(base, controller, x, y, z, now);
      return;
    }

    float tx, ty, to_end, d2 = 0;
    g_tick_z = z;
    if (g_follow)
    {
      uint32_t partner = PartnerPawn(base, controller);
      if (!partner)
      {
        Stand(now);
        return;
      }
      tx = LoadF32(base, partner + kActorLocation), ty = LoadF32(base, partner + kActorLocation + 4);
      to_end = std::hypot(tx - x, ty - y);
      if (to_end < float(REXCVAR_GET(ao2_autopilot_follow_distance)))
      {
        g_stuck_since = now;
        Stand(now);
        return;
      }
    }
    else if (g_route.empty())
    {
      Stand(now);
      return;
    }
    else if (Along along = RouteTarget(
                 x, y, now < g_precise_until ? std::min(kPreciseLookahead, g_route_lookahead) : g_route_lookahead, tx, ty,
                 to_end, d2);
             along == Along::kArrived && g_next_action < g_actions.size())
    {
      // At the end with an action still to do: that first, not done yet.
      tx = g_actions[g_next_action].at.x, ty = g_actions[g_next_action].at.y;
    }
    else if (along != Along::kRun)
    {
      if (along == Along::kArrived)
      {
        Logf("arrived at (%.0f %.0f %.0f)\n", x, y, z);
        Stop("arrived", false);
        return;
      }
      // The level moves the player on from here (a cutscene, a door): stand
      // (A now and then) until it did.
      g_stuck_since = now;
      if (now >= g_next_log)
      {
        g_next_log = now + std::chrono::seconds(2);
        Logf("piece end at (%.0f %.0f %.0f), segment %zu: waiting to be moved on\n", x, y, z, g_seg);
      }
      Stand(now);
      return;
    }

    // A "shoot" or "use" happens at its place: the player goes right there
    // (the lookahead would cut past it), slowly at the end.
    float approach = 1.0f;
    if (g_next_action < g_actions.size())
    {
      const Action &a = g_actions[g_next_action];
      float d = std::hypot(a.at.x - x, a.at.y - y);
      if ((a.shots > 0 || a.boost || a.exact || !a.use_actor.empty()) && g_seg + 2 >= a.route_index && d < kApproachFrom)
      {
        tx = a.at.x, ty = a.at.y;
        approach = d < kApproachSlow ? 0.5f : 1.0f;
      }
    }

    float yaw = ViewYaw(base, controller);
    float dx = tx - x, dy = ty - y;
    float len = std::max(std::hypot(dx, dy), 1.0f);
    dx /= len, dy /= len;
    float forward = dx * std::cos(yaw) + dy * std::sin(yaw);
    float right = -dx * std::sin(yaw) + dy * std::cos(yaw);
    float error = std::atan2(right, forward); // > 0: the target is to the right
    float speed = float(REXCVAR_GET(ao2_autopilot_speed)) * approach;
    float turn = std::fabs(error) < 0.05f ? 0.0f : std::clamp(error * float(REXCVAR_GET(ao2_autopilot_turn)), -1.0f, 1.0f);

    // The next action point: its button once there (one left behind - the
    // route went on past it - is dropped).
    while (g_next_action < g_actions.size() && g_seg > g_actions[g_next_action].route_index + 3)
    {
      Logf("action %zu: passed by\n", g_next_action);
      ++g_next_action;
    }
    if (g_next_action < g_actions.size() && now >= g_hold_until && now >= g_press_until)
    {
      const Action &a = g_actions[g_next_action];
      // Only once the run got that far along the route (two presses close
      // together must not both go at the first).
      bool there = g_seg + 2 >= a.route_index && std::hypot(a.at.x - x, a.at.y - y) < a.radius &&
                   std::fabs(a.at.z - z) < 300.0f;
      if (there && a.exact)
      {
        Logf("action %zu at (%.0f %.0f %.0f): got there\n", g_next_action, a.at.x, a.at.y, a.at.z);
        ++g_next_action;
      }
      else if (there && a.clear > 0.0f)
      {
        g_clear_radius = a.clear;
        g_clear_start = g_clear_seen = now;
        g_clear_hold = a.hold;
        Logf("action %zu at (%.0f %.0f %.0f): clear %.0f\n", g_next_action, a.at.x, a.at.y, a.at.z, a.clear);
        ++g_next_action;
      }
      else if (there && !a.console.empty())
      {
        Logf("action %zu at (%.0f %.0f %.0f): console %s\n", g_next_action, a.at.x, a.at.y, a.at.z, a.console.c_str());
        ao2::console::Queue(a.console);
        ++g_next_action;
      }
      else if (there && a.boost)
      {
        Logf("action %zu at (%.0f %.0f %.0f): boost towards (%.0f %.0f)\n", g_next_action, a.at.x, a.at.y, a.at.z,
             a.target.x, a.target.y);
        g_boosting = true;
        g_boost_target = a.target;
        g_boost_z = z;
        g_use_start = g_use_next_press = now;
        g_press_button = kButtonA;
        ++g_next_action;
      }
      else if (there && !a.use_actor.empty())
      {
        g_use_event = FindUseEvent(base, a.use_actor, a.use_request);
        g_use_button = a.button ? uint16_t(a.button) : kButtonA;
        if (g_use_event)
        {
          Logf("action %zu at (%.0f %.0f %.0f): use %s %s\n", g_next_action, a.at.x, a.at.y, a.at.z,
               a.use_actor.c_str(), a.use_request.c_str());
          g_use_count = LoadU32(base, g_use_event + kEventTriggerCount);
          g_use_or.clear();
          for (const std::string &other : a.use_or)
          {
            g_use_or.push_back(FindUseEvent(base, other, a.use_request));
          }
          g_use_was_on = false;
          g_use_start = g_use_next_press = g_use_nearer_at = g_use_side_step_until = now;
          g_use_nearest = INFINITY;
          g_use_z = z;
          g_use_side_steps = 0;
          g_press_button = kButtonA;
          ++g_next_action;
        }
        else
        {
          // Not passed by: the run stops here for want of progress, and says why.
          g_hold_until = now + std::chrono::seconds(1);
          g_hold_x = x, g_hold_y = y;
          Logf("use: no event %s %s yet\n", a.use_actor.c_str(), a.use_request.c_str());
        }
      }
      else if (there && a.shots > 0)
      {
        g_shots_left = a.shots;
        g_shot_target = a.target;
        g_shot_fired = false;
        g_aim_start = g_on_target_since = g_next_shot = g_trigger_since = g_trigger_off_until = now;
        Logf("action %zu at (%.0f %.0f %.0f): shoot (%.0f %.0f %.0f) x%d\n", g_next_action, a.at.x, a.at.y, a.at.z,
             a.target.x, a.target.y, a.target.z, a.shots);
        ++g_next_action;
      }
      else if (there)
      {
        g_press_until = now + kPressTime;
        g_press_button = a.button;
        if (a.button == kButtonA)
        {
          g_hold_until = now + kActionHold;
        }
        g_hold_x = x, g_hold_y = y;
        Logf("action %zu at (%.0f %.0f %.0f): %s\n", g_next_action, a.at.x, a.at.y, a.at.z,
             NameOf(a.button));
        ++g_next_action;
      }
    }

    // Stuck: the stick is pushed but the pawn stays put (a corner the route
    // cuts, a low wall, a door) -> by turns: Y (vault), a step back and to the
    // side, A (action). After any of them the route is followed closely for
    // a while (kPreciseLookahead) instead of cutting the corner again.
    // Some of the level's cinematics do not put the controller in cinematic
    // mode: the pawn just stands. They end by themselves; no buttons meanwhile.
    // Only for so long: some matinees play on in the background of a level.
    if (ao2::skip::StoryMatineePlaying() && std::hypot(x - g_stuck_x, y - g_stuck_y) <= kStuckMove &&
        now - g_stuck_since > kStuckTime && now - g_moved_at < kMatineeWait)
    {
      g_stuck_since = now;
      Logf("cutscene: a matinee plays, waiting\n");
    }
    // A scene that stands still for long waits for a choice (take the weapons or not):
    // A is the first of the two, and everywhere else it does nothing during a scene.
    if (ao2::skip::StoryMatineePlaying() && now - g_moved_at > kChoiceWait && now - g_moved_at < kMatineeWait &&
        now >= g_next_choice)
    {
      g_next_choice = now + kChoiceAgain;
      g_press_until = now + kPressTime;
      g_press_button = kButtonA;
      Logf("cutscene: stands still, A for a choice\n");
    }
    // Turning back to the route after a fight is no sign of being stuck.
    if (std::fabs(error) > kStuckTurn)
    {
      g_stuck_since = now;
    }
    // Walking slowly up to an action point covers less ground: no reason to think him stuck.
    if (std::hypot(x - g_stuck_x, y - g_stuck_y) > kStuckMove * approach * approach)
    {
      g_moved_at = now;
      // Free for a while: the next time starts with Y again.
      if (now - g_last_stuck > std::chrono::seconds(5))
      {
        g_stuck_presses = 0;
      }
      g_stuck_x = x, g_stuck_y = y, g_stuck_since = now;
    }
    else if (now - g_stuck_since > kStuckTime && now >= g_hold_until && now >= g_back_off_until)
    {
      g_stuck_since = g_last_stuck = now;
      g_precise_until = now + kPreciseTime;
      // Held by a scene short of the action's point, the choice went by the A above and
      // the scene put the player elsewhere: nothing left to walk back for.
      if (g_next_action < g_actions.size() && !g_actions[g_next_action].use_actor.empty())
      {
        const Action &a = g_actions[g_next_action];
        uint32_t event = FindUseEvent(base, a.use_actor, a.use_request);
        if (!event || LoadU32(base, event + kEventTriggerCount) > 0) // none: unloaded along with its scene
        {
          Logf("action %zu: use %s %s went off already\n", g_next_action, a.use_actor.c_str(), a.use_request.c_str());
          ++g_next_action;
          return;
        }
      }
      // Backing off, and every third time A: over a low wall, or through a door nobody
      // put in the route. Not beside a turret, which it mans. No Y: beside the partner
      // it starts rock-paper-scissors, which holds the player until cancelled.
      const char *what;
      if (g_stuck_presses % 3 == 2 && !TurretNear(base, pawn, x, y))
      {
        // An action takes a while and other input may cancel it: hands off meanwhile.
        g_press_until = now + kPressTime;
        g_press_button = kButtonA;
        g_hold_until = now + kActionHold;
        what = "A";
      }
      else
      {
        g_back_off_until = now + kBackOffTime;
        g_back_off_side = g_stuck_presses % 4 ? 1.0f : -1.0f;
        what = g_back_off_side > 0 ? "back off right" : "back off left";
      }
      ++g_stuck_presses;
      Logf("stuck at (%.0f %.0f %.0f), segment %zu: %s (%d)\n", x, y, z, g_seg, what, g_stuck_presses);
    }
    if (now < g_back_off_until)
    {
      g_stuck_x = x, g_stuck_y = y, g_stuck_since = now;
      PressPad(now, g_back_off_side * 0.7f, -0.7f, 0);
    }
    else if (now < g_hold_until)
    {
      g_stuck_x = x, g_stuck_y = y, g_stuck_since = now;
      if (std::hypot(x - g_hold_x, y - g_hold_y) > 300.0f)
      {
        g_hold_until = now; // moved (pulled up, climbed): go on
      }
      PressPad(now, 0, 0, 0);
    }
    else
    {
      g_hold_x = x, g_hold_y = y;
      PressPad(now, right * speed, forward * speed, turn);
    }

    if (now >= g_next_log)
    {
      g_next_log = now + std::chrono::milliseconds(500);
      Logf("pos (%.0f %.0f %.0f) seg %zu/%zu off %.0f target (%.0f %.0f) yaw %.0f err %.0f deg, to end %.0f\n", x, y, z,
           g_seg, g_follow ? 0 : g_route.size() - 1, std::sqrt(d2), tx, ty, yaw * 57.29578f, error * 57.29578f,
           to_end);
    }
  }

  void NotePlayerButtons(uint16_t buttons, uint8_t lt, uint8_t rt)
  {
    constexpr uint16_t kStart = 0x0010; // the pause menu: not a level action
    uint32_t now = (buttons & ~kStart) | (lt > 128 ? kLeftTrigger : 0) | (rt > 128 ? kRightTrigger : 0);
    uint32_t before = g_player_held.exchange(now);
    if (uint32_t down = now & ~before)
    {
      g_player_pressed.fetch_or(down);
    }
  }

  bool CurrentPad(Pad &pad)
  {
    if (!g_active.load(std::memory_order_relaxed))
    {
      return false;
    }
    uint64_t v = g_pad.load(std::memory_order_relaxed);
    pad.lx = int16_t(v), pad.ly = int16_t(v >> 16), pad.rx = int16_t(v >> 32), pad.ry = int16_t(v >> 48);
    pad.buttons = g_buttons.load(std::memory_order_relaxed);
    uint16_t triggers = g_triggers.load(std::memory_order_relaxed);
    pad.lt = uint8_t(triggers >> 8), pad.rt = uint8_t(triggers);
    pad.packet = g_packet.load(std::memory_order_relaxed);
    return true;
  }
} // namespace ao2::autopilot
