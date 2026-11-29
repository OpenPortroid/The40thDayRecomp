// decouple.cpp - Rendering decoupled from the simulation.
//
// Every frame the game thread (sub_82770FF8) runs the frame sync tick
// (sub_82C9C510, the lockstep in online co-op) and then GEngine->Tick
// (UAO2GameEngine vtable 0x82067BD8 +304 = UGameEngine::Tick, sub_829B3D48,
// f1 = DeltaSeconds): the world tick (GWorld: actors, physics, animation,
// cameras) and, near its end, the viewport draw sub_82996190(GEngine) (at
// 0x829B4794): views, audio listener, HUD, the scene to the rendering
// thread, ending with the end-drawing-viewport command that presents
// (sub_82936528 -> sub_82913FD8). The call to [[GEngine +816] +232] vtable
// +312 after it (0x829B4A48) is not the scene draw: called alone it
// presented only now and then.
//
// With ao2_decouple the simulation steps at a fixed ao2_sim_hz, by exactly
// 1 / ao2_sim_hz seconds (frame_time.cpp), and the frames in between (the
// frame limiter still paces all of them at ao2_fps_target) are render-only:
// no frame sync tick, no world tick, only the interpolated viewport draw.
// Offline, when rendering falls behind the simulation schedule, a step can
// cover more time so that the world keeps up with the wall clock.
//
// Online co-op: both machines must step the same way, so they share one
// ao2_decouple / ao2_sim_hz - the one of the player hosting the lobby game,
// passed in the presence packets (coop_invite.cpp). The host turns
// decoupling on only once the partner has the same settings in effect; the
// partner without the host's settings keeps it off. Both take the settings
// at a level start (the lockstep's frame 0) and keep them through the level. When a step has to wait for the partner's
// input, the frame sync tick loops (pump the network, appSleep(0)
// sub_82CFC748 returning to 0x82C9C6F8, update the connections, check) with
// the whole game thread; that sleep draws the last state again at the frame
// rate instead, so the screen keeps going.
//
// The draw runs UnrealScript (HUD, the camera's view point), and its Rand()
// / FRand() take numbers from rand() (sub_82D807A8): the shared state
// [0x83725790] while [0x837619E8] is set and on the thread in [0x83715E40],
// otherwise each thread's own state at [[r13] + 4]. Both are put back after
// every extra draw, so render-only frames do not change what the simulation
// draws next.
//
// The draw also reached a world update that takes rand() numbers (see the
// sub_82C101D0 hook): extra draws skip it.
//
// --ao2_decouple_debug=true logs frame counts and times once a second to
// decouple.log, and every rand() taken inside an extra draw.
#include "decouple.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstdio>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "coop.h"
#include "coop_invite.h"
#include "draw_trace.h"
#include "guest_call.h"
#include "log_files.h"
#include "ue3_reflect.h"

REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DEFINE_BOOL(ao2_decouple_world_time, true, "Gameplay",
                    "With ao2_decouple: the viewport draw gets the world time of what it shows (one step behind, "
                    "between the steps) instead of the last step's");
int32_t FpsTarget(); // midasm_hooks.cpp

REXCVAR_DEFINE_BOOL(ao2_decouple, true, "Gameplay",
                    "The simulation targets ao2_sim_hz, frames in between only draw. "
                    "Online co-op: the setting of the player hosting the game is used by both");
REXCVAR_DEFINE_INT32(ao2_sim_hz, 60, "Gameplay", "Simulation steps per second with ao2_decouple")
    .range(20, 240);
REXCVAR_DEFINE_BOOL(ao2_decouple_debug, false, "Debug", "Log ao2_decouple frame statistics to decouple.log");
REXCVAR_DEFINE_BOOL(ao2_decouple_draw, true, "Debug",
                    "ao2_decouple: frames between simulation steps draw (false: they do nothing, for tests)");
REXCVAR_DEFINE_BOOL(ao2_coop_step_slip, true, "Online",
                    "Online co-op: a simulation step that waited for the partner moves the next steps by that "
                    "wait, so the two machines settle in step instead of one waiting every step");

namespace
{
  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  constexpr uint32_t kEngine = ao2::guest::kEngine; // GEngine
  constexpr uint32_t kWorld = 0x837BCE50;           // GWorld
  constexpr uint32_t kRandState = 0x83725790;       // shared rand() state
  constexpr uint32_t kEngineTick = 0x829B3D48;      // UGameEngine::Tick, GEngine vtable +304
  constexpr uint32_t kRedrawViewports = 0x82996190; // (GEngine) the viewport draw
  constexpr uint32_t kWorldIsPaused = 0x829E8F28;    // UWorld::IsPaused
  constexpr uint32_t kWorldInfoTimeSeconds = 732;
  constexpr uint32_t kWorldInfoRealTimeSeconds = 736;
  constexpr uint32_t kWorldInfoDeltaSeconds = 740;
  constexpr uint32_t kGameViewport = 816;           // UGameEngine::GameViewport
  constexpr uint32_t kRenderFence = 0x837912A0;     // the game thread's render command fence
  constexpr uint32_t kFenceBegin = 0x82826F78;      // (fence)
  constexpr uint32_t kFenceWait = 0x828297A0;       // (fence, frames in flight)
  constexpr uint32_t kAfterWaitSleep = 0x82C9C6F8;  // return address of the sync tick's appSleep
  constexpr uint32_t kNoSyncFrame = 0xFFFFFFFF;     // SyncFrame outside a level

  // A simulation step is due this close to its time (the frame limiter
  // wakes a little late or early).
  constexpr double kDueToleranceMs = 1.5;
  // Online, restart the clock after this many overdue steps.
  constexpr double kMaxBehindSteps = 4.0;
  // Bound a single time report or offline step after a hitch.
  constexpr double kMaxStepMs = 100.0;
  // A long suspension is a load or a stalled connection, not a new rate.
  constexpr double kResetOnlineClockMs = 250.0;

  double NowMs()
  {
    static const double ms_per_tick = [] {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      return 1000.0 / double(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) * ms_per_tick;
  }

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("decouple.log");
    if (!f)
    {
      return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(f, "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  uint32_t VirtualFn(const uint8_t *base, uint32_t object, uint32_t offset)
  {
    return LoadU32(base, LoadU32(base, object) + offset);
  }

  // The game viewport client a render-only frame draws, or 0 when there is
  // none.
  uint32_t ViewportClient(const uint8_t *base)
  {
    uint32_t engine = LoadU32(base, kEngine);
    return engine ? LoadU32(base, engine + kGameViewport) : 0;
  }

  using Settings = ao2::invite::SimSettings;

  // Game-thread state (the frame sync tick and GEngine->Tick run there).
  Settings g_settings;        // in effect
  bool g_render_only = false; // this frame: GEngine->Tick only draws
  double g_next_sim_ms = 0;   // when the next simulation step is due; 0 = off
  double g_next_report_ms = 0; // online timing proposals, independent of wait-induced schedule slips
  double g_last_draw_ms = 0;  // start of the last frame
  double g_draw_interval_ms = 0; // smoothed interval between presented views
  bool g_slow_camera_cadence = false;
  uint32_t g_sim_steps = 0;   // since decoupling went on
  uint32_t g_world_steps = 0; // world ticks run (GEngine->Tick of a simulation step)
  double g_world_step_ms = 0; // start of the frame of the last world tick
  double g_step_ms = 0;       // duration of the current simulation step
  bool g_in_extra_draw = false;
  thread_local bool t_drawing_paused_world = false;
  bool g_network = false; // in a network game last frame

  // Network game: the settings to take at the next level start (the host's,
  // as the presence packets tell) and the lockstep frame last seen.
  Settings g_pending;
  uint32_t g_last_sync_frame = 0xFFFFFFFF;

  // The settings in effect. In a network game the lockstep's frame number
  // (coop.h SyncFrame) starts again from 0 with each level on both machines:
  // the settings agreed in the lobby take effect there, on the same frame on
  // both, and stay until the next level (decoupling is off in the lobby).
  Settings Update(const uint8_t *base)
  {
    Settings own;
    own.decouple = REXCVAR_GET(ao2_decouple) && REXCVAR_GET(ao2_fps_unlock);
    own.sim_hz = std::clamp(REXCVAR_GET(ao2_sim_hz), 20, 240);
    own.adaptive_step = own.decouple;
    Settings next = own;
    bool network = ao2::coop::InNetworkGame(base);
    if (network)
    {
      Settings pending = own;
      const char *why = "";
      if (ao2::invite::HostingGame())
      {
        if (pending.adaptive_step && !ao2::invite::PartnerHasInEffect(pending))
        {
          pending.adaptive_step = false;
        }
        if (pending.decouple && !ao2::invite::PartnerHasInEffect(pending))
        {
          pending.decouple = false;
          why = "the partner has not taken it yet";
        }
        else
        {
          why = "hosting";
        }
      }
      else if (Settings host; ao2::invite::HostSimSettings(&host))
      {
        pending = host;
        pending.sim_hz = std::clamp(pending.sim_hz, 20, 240);
        why = "the host's";
      }
      else
      {
        pending.decouple = false;
        why = "nothing from the host";
      }
      if (!(pending == g_pending))
      {
        Log("network game: next level with decouple %d, sim %d Hz, adaptive timing %d (%s)", pending.decouple,
            pending.sim_hz, pending.decouple && pending.adaptive_step, why);
        g_pending = pending;
      }
      uint32_t frame = ao2::coop::SyncFrame(base);
      next = g_settings;
      if (!g_network)
      {
        next.decouple = false; // the lobby
      }
      else if (frame != kNoSyncFrame && (g_last_sync_frame == kNoSyncFrame || frame < g_last_sync_frame))
      {
        Log("level start (lockstep frame %u after %u)", frame, g_last_sync_frame);
        next = g_pending;
        g_next_report_ms = 0;
      }
      g_last_sync_frame = frame;
    }
    else
    {
      g_pending = Settings{};
      g_last_sync_frame = kNoSyncFrame;
    }
    g_network = network;
    ao2::invite::SetSimSettings(own, network ? g_pending : next);
    if (!(next == g_settings))
    {
      Log("settings: decouple %d, sim %d Hz (own: %d, %d Hz%s)", next.decouple, next.sim_hz, own.decouple, own.sim_hz,
          network ? ", network game" : "");
      if (next.decouple && !REXCVAR_GET(ao2_fps_unlock))
      {
        Log("  warning: ao2_fps_unlock is off here - at the game's 30 FPS the simulation cannot keep up");
      }
    }
    g_settings = next;
    return next;
  }

  struct Stats
  {
    double window_start = 0, last_frame = 0, last_sim = 0;
    uint32_t frames = 0, sims = 0, gaps = 0, draws = 0, no_viewport = 0, rand_restores = 0, wait_draws = 0, slips = 0,
             world_updates_skipped = 0;
    double frame_max = 0, sim_gap_sum = 0, sim_gap_max = 0;
    double tick_sum = 0, tick_max = 0, draw_sum = 0, draw_max = 0;

    void Frame(double now, bool sim)
    {
      if (window_start == 0)
      {
        window_start = now;
      }
      if (last_frame > 0)
      {
        frame_max = std::max(frame_max, now - last_frame);
      }
      last_frame = now;
      frames++;
      if (sim)
      {
        if (last_sim > 0)
        {
          sim_gap_sum += now - last_sim;
          sim_gap_max = std::max(sim_gap_max, now - last_sim);
          gaps++;
        }
        last_sim = now;
        sims++;
      }
      double elapsed = now - window_start;
      if (elapsed < 1000.0 || !REXCVAR_GET(ao2_decouple_debug))
      {
        return;
      }
      Log("fps=%.1f (frame max %.1f ms) | sim %.1f/s, gap avg %.2f max %.2f ms, engine tick avg %.2f max %.2f "
          "ms | draw-only %u, avg %.2f max %.2f ms, no viewport %u | drawn while waiting %u | rand restored %u | "
          "steps moved after a wait %u | world updates skipped %u",
          (frames + wait_draws) * 1000.0 / elapsed, frame_max, sims * 1000.0 / elapsed,
          gaps ? sim_gap_sum / gaps : 0.0, sim_gap_max, sims ? tick_sum / sims : 0.0, tick_max, draws,
          draws ? draw_sum / draws : 0.0, draw_max, no_viewport, wait_draws, rand_restores, slips,
          world_updates_skipped);
      double keep_sim = last_sim;
      *this = Stats{};
      window_start = last_frame = now;
      last_sim = keep_sim;
    }
  } g_stats;

  void NoteDrawStart(double now)
  {
    // Use the nominal simulation period. The actual step stretches at low
    // FPS, so comparing against it would hide sustained render slowdown.
    const double period = g_settings.decouple ? 1000.0 / g_settings.sim_hz : 25.0;
    if (g_last_draw_ms > 0.0)
    {
      // Bound a single hitch's influence and wait for cadence to recover
      // before re-enabling interpolation.
      const double interval = std::min(now - g_last_draw_ms, 2.0 * period);
      g_draw_interval_ms = g_draw_interval_ms > 0.0 ? g_draw_interval_ms + 0.25 * (interval - g_draw_interval_ms)
                                                   : interval;
      const double tolerance = g_slow_camera_cadence ? 0.5 * kDueToleranceMs : kDueToleranceMs;
      g_slow_camera_cadence = g_draw_interval_ms > period + tolerance;
    }
    g_last_draw_ms = now;
  }

  // The viewport draw of UGameEngine::Tick (0x829B4794), on the last
  // simulated state, the rand() states kept.
  void DrawOnly(PPCContext &ctx, uint8_t *base)
  {
    double start = NowMs();
    uint32_t rand_state = LoadU32(base, kRandState);
    uint32_t tls = ctx.r13.u32 ? LoadU32(base, ctx.r13.u32) : 0;
    uint32_t thread_rand_state = tls ? LoadU32(base, tls + 4) : 0;
    uint32_t stack = ao2::guest::ScratchStack(ctx);
    ao2::draw_trace::Before(base);
    g_in_extra_draw = true;
    uint32_t engine = LoadU32(base, kEngine);
    if (engine && ViewportClient(base) && REXCVAR_GET(ao2_decouple_draw))
    {
      ao2::guest::Call(ctx, base, kRedrawViewports, stack, engine);
    }
    else
    {
      g_stats.no_viewport++;
    }
    g_in_extra_draw = false;
    ao2::draw_trace::After(base);
    if (LoadU32(base, kRandState) != rand_state)
    {
      StoreU32(base, kRandState, rand_state);
      g_stats.rand_restores++;
    }
    if (tls && LoadU32(base, tls + 4) != thread_rand_state)
    {
      StoreU32(base, tls + 4, thread_rand_state);
      g_stats.rand_restores++;
    }
    double ms = NowMs() - start;
    g_stats.draws++;
    g_stats.draw_sum += ms;
    g_stats.draw_max = std::max(g_stats.draw_max, ms);
  }
} // namespace

namespace ao2::decouple
{
  double SimPeriodMs()
  {
    return g_settings.decouple ? 1000.0 / g_settings.sim_hz : 0.0;
  }

  // The steps are due on a fixed schedule (BeginFrame). Online, a machine
  // whose schedule runs ahead of the partner's by more than the lockstep's
  // lead waits in the sync tick for the partner's frame - and, the schedule
  // staying where it was, in the next step again by as much. A step that
  // waited puts the next one a period (plus a little slack for jitter) after
  // the wait ended: the schedules settle one lead apart.
  void AfterSyncTick(uint8_t *base, double tick_ms, double sim_dt)
  {
    g_step_ms = sim_dt * 1000.0;
    constexpr double kWaitedMs = 1.0;
    constexpr double kSlackMs = 1.0;
    if (!REXCVAR_GET(ao2_coop_step_slip) || !g_settings.decouple || g_next_sim_ms == 0 || tick_ms < kWaitedMs ||
        !ao2::coop::InNetworkGame(base))
    {
      return;
    }
    double next = NowMs() + 1000.0 / g_settings.sim_hz + kSlackMs;
    if (next > g_next_sim_ms)
    {
      g_next_sim_ms = next;
      g_stats.slips++;
    }
  }

  // appSleep(seconds f1) of the sync tick's wait for the partner's input:
  // draw the last state again once a frame time has passed, as the game
  // thread's frame does (the render command fence keeps at most one frame
  // in flight), instead of only yielding.
  bool WaitSleep(PPCContext &ctx, uint8_t *base)
  {
    if (ctx.lr != kAfterWaitSleep || !g_settings.decouple || g_sim_steps == 0 || !ao2::coop::InNetworkGame(base))
    {
      return false;
    }
    double now = NowMs();
    if (now - g_last_draw_ms < 1000.0 / std::max(FpsTarget(), 20) - 0.25)
    {
      return false;
    }
    NoteDrawStart(now);
    DrawOnly(ctx, base);
    uint32_t stack = ao2::guest::ScratchStack(ctx);
    ao2::guest::Call(ctx, base, kFenceBegin, stack, kRenderFence);
    ao2::guest::Call(ctx, base, kFenceWait, stack, kRenderFence, 1);
    g_stats.wait_draws++;
    return true;
  }

  bool Active()
  {
    return g_settings.decouple && g_sim_steps > 0;
  }

  uint32_t WorldStep()
  {
    return g_world_steps;
  }

  bool InExtraDraw()
  {
    return g_in_extra_draw;
  }

  bool DrawingPausedWorld()
  {
    return t_drawing_paused_world;
  }

  bool SlowCameraCadence()
  {
    return g_slow_camera_cadence;
  }

  double Alpha()
  {
    return g_step_ms > 0.0 ? std::clamp((g_last_draw_ms - g_world_step_ms) / g_step_ms, 0.0, 1.0) : 0.0;
  }

  bool BeginFrame(PPCContext &ctx, uint8_t *base, double *sim_dt, double *report_dt)
  {
    (void)ctx;
    *sim_dt = 0;
    *report_dt = 0.0;
    g_render_only = false;
    Settings previous = g_settings;
    bool was_network = g_network;
    Settings settings = Update(base);
    const double now = NowMs();
    NoteDrawStart(now);
    if (!settings.decouple)
    {
      g_next_sim_ms = 0;
      g_next_report_ms = 0;
      g_sim_steps = 0;
      g_step_ms = 0;
      return false;
    }
    if (!g_network && (was_network || previous.sim_hz != settings.sim_hz))
    {
      g_next_sim_ms = 0;
    }
    double period = 1000.0 / settings.sim_hz;
    // Draw-only needs something drawn by a simulation step before it.
    bool can_draw = g_sim_steps > 0 && LoadU32(base, kWorld) && ViewportClient(base);
    if (g_next_sim_ms == 0 || !can_draw || now >= g_next_sim_ms - kDueToleranceMs)
    {
      if (g_next_sim_ms == 0)
      {
        uint32_t engine = LoadU32(base, kEngine);
        uint32_t tick = engine ? VirtualFn(base, engine, 304) : 0;
        Log("decoupling on: sim %d Hz, GEngine->Tick = %08X (expected %08X)", settings.sim_hz, tick, kEngineTick);
      }
      if (g_next_sim_ms == 0 || (g_network && now - g_next_sim_ms > kMaxBehindSteps * period))
      {
        g_next_sim_ms = now;
      }
      double step = period;
      if (!g_network)
      {
        // Allow a period of deadline jitter without changing the step.
        // When the loop falls further behind, advance the world and the
        // deadline by the extra time. Discard excess time after a long hitch.
        double overdue = std::max(0.0, now - g_next_sim_ms - period);
        step += overdue;
      }
      else if (settings.adaptive_step)
      {
        // The lockstep bounds how far one player can get ahead. Over time
        // both clocks see the same step rate, including waits for input.
        // Keep the proposal clock separate from the pacing clock's slips.
        if (g_next_report_ms == 0 || now - g_next_report_ms > kResetOnlineClockMs)
        {
          g_next_report_ms = now;
        }
        const double overdue = std::max(0.0, now - g_next_report_ms - period);
        g_next_report_ms += period + overdue;
        *report_dt = std::min(period + overdue, kMaxStepMs) / 1000.0;
      }
      g_next_sim_ms += step;
      g_step_ms = std::min(step, kMaxStepMs);
      g_sim_steps++;
      *sim_dt = step == period ? 1.0 / settings.sim_hz : g_step_ms / 1000.0;
      g_stats.Frame(now, true);
      return false;
    }
    g_render_only = true;
    g_stats.Frame(now, false);
    return true;
  }
} // namespace ao2::decouple

// FSceneViewFamily's gameplay constructor. In lockstep the native real
// time is constant across extra draws, so the renderer reuses its temporal
// view on those frames. Give the view family its own clock without changing
// WorldInfo or the time seen by the gameplay camera.
extern "C" REX_FUNC(__imp__sub_82843860);
extern "C" REX_FUNC(sub_82843860)
{
  constexpr uint32_t kPrimaryViewFamily = 0x82BD5134;
  if (uint32_t(ctx.lr) != kPrimaryViewFamily || !ao2::decouple::Active() ||
      !REXCVAR_GET(ao2_decouple_world_time) || !ao2::coop::InNetworkGame(base))
  {
    __imp__sub_82843860(ctx, base);
    return;
  }

  static uint32_t last_world = 0;
  static double last_guest_time = 0.0, start_ms = 0.0, start_time = 0.0;
  const uint32_t world = LoadU32(base, kWorld);
  const double native_time = ctx.f3.f64;
  const double now_ms = NowMs();
  if (start_ms == 0.0 || last_world != world || native_time < last_guest_time || ao2::decouple::DrawingPausedWorld())
  {
    last_world = world;
    start_ms = now_ms;
    start_time = native_time;
  }
  last_guest_time = native_time;
  ctx.f3.f64 = start_time + (now_ms - start_ms) * 0.001;
  __imp__sub_82843860(ctx, base);
  ctx.f3.f64 = native_time;
}

// UGameEngine::Tick(this, DeltaSeconds f1): on a render-only frame only the
// viewport draw.
extern "C" REX_FUNC(__imp__sub_829B3D48);
extern "C" REX_FUNC(sub_829B3D48)
{
  if (!g_render_only)
  {
    double start = NowMs();
    g_world_steps++;
    g_world_step_ms = g_last_draw_ms;
    __imp__sub_829B3D48(ctx, base);
    double ms = NowMs() - start;
    g_stats.tick_sum += ms;
    g_stats.tick_max = std::max(g_stats.tick_max, ms);
    return;
  }
  g_render_only = false;
  DrawOnly(ctx, base);
}

// The viewport draw (GEngine): the view families take the world's time
// (WorldInfo.TimeSeconds / RealTimeSeconds / DeltaSeconds), and the
// renderer counts a frame whose real time did not move (the view state
// keeps the last one, +0x210) as the same frame - render-only frames then
// kept the motion blur's previous view of the last step, and cutscenes
// (with motion blur) shook and doubled, more the longer the step. While decoupled the draw gets the time of
// what it shows: one step behind, `alpha` of the way to the last step (as
// the interpolated camera and objects), put back afterwards.
extern "C" REX_FUNC(__imp__sub_82996190);
extern "C" REX_FUNC(sub_82996190)
{
  ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Render);
  const uint32_t controller = ao2::guest::LocalController(base);
  const uint32_t world = LoadU32(base, kWorld);
  if (controller && world && ao2::guest::Call(ctx, base, kWorldIsPaused, ao2::guest::ScratchStack(ctx), world))
  {
    // TimeSeconds stops advancing on pause. Subtracting the running frame
    // fraction from it makes the renderer's time oscillate each step.
    const bool was_paused = t_drawing_paused_world;
    t_drawing_paused_world = true;
    __imp__sub_82996190(ctx, base);
    t_drawing_paused_world = was_paused;
    return;
  }
  // The draw itself can update camera modifiers and render timestamps.
  // In lockstep they must see world time, never the local interpolation clock.
  if (ao2::coop::InNetworkGame(base))
  {
    __imp__sub_82996190(ctx, base);
    return;
  }
  static int32_t world_info_offset = -1;
  if (world_info_offset < 0)
  {
    world_info_offset = ao2::ue3::PropertyOffset(base, "Actor", "WorldInfo");
  }
  uint32_t info = controller && world_info_offset >= 0 ? LoadU32(base, controller + world_info_offset) : 0;
  if (!ao2::decouple::Active() || !info || !REXCVAR_GET(ao2_decouple_world_time))
  {
    __imp__sub_82996190(ctx, base);
    return;
  }
  uint32_t time = LoadU32(base, info + kWorldInfoTimeSeconds);
  uint32_t real_time = LoadU32(base, info + kWorldInfoRealTimeSeconds);
  uint32_t delta = LoadU32(base, info + kWorldInfoDeltaSeconds);
  float step = float(g_step_ms / 1000.0);
  float behind = float(1.0 - ao2::decouple::Alpha()) * step;
  float shown = std::bit_cast<float>(time) - behind;
  static float last_shown = 0.0f;
  float since = shown - last_shown;
  last_shown = shown;
  ao2::guest::StoreU32(base, info + kWorldInfoTimeSeconds, std::bit_cast<uint32_t>(shown));
  ao2::guest::StoreU32(base, info + kWorldInfoRealTimeSeconds,
                       std::bit_cast<uint32_t>(std::bit_cast<float>(real_time) - behind));
  ao2::guest::StoreU32(base, info + kWorldInfoDeltaSeconds,
                       std::bit_cast<uint32_t>(since > 0.0f && since < 0.25f ? since : step));
  __imp__sub_82996190(ctx, base);
  ao2::guest::StoreU32(base, info + kWorldInfoTimeSeconds, time);
  ao2::guest::StoreU32(base, info + kWorldInfoRealTimeSeconds, real_time);
  ao2::guest::StoreU32(base, info + kWorldInfoDeltaSeconds, delta);
}


// UWorld update sub_82C101D0(GWorld, ...) (UGameEngine::Tick calls it too):
// the viewport draw reaches it (sub_82936528 -> sub_82DCD988 ->
// sub_82BD4D58), and in an extra draw it set up what the next tick would
// have - taking rand() numbers on one machine at a time the partner did not
// (a desync on frame ~790 of 01_00). Extra draws leave it to the next
// simulation step.
extern "C" REX_FUNC(__imp__sub_82C101D0);
extern "C" REX_FUNC(sub_82C101D0)
{
  if (g_in_extra_draw)
  {
    g_stats.world_updates_skipped++;
    return;
  }
  ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Simulation);
  __imp__sub_82C101D0(ctx, base);
}

namespace ao2::decouple
{
  void LogExtraDrawCall(const char *what, PPCContext &ctx, uint8_t *base)
  {
    if (!g_in_extra_draw || !REXCVAR_GET(ao2_decouple_debug))
    {
      return;
    }
    // The return addresses in the back chain of the guest stack.
    char chain[256];
    int n = std::snprintf(chain, sizeof(chain), "%08X", uint32_t(ctx.lr));
    uint32_t sp = ctx.r1.u32;
    for (int i = 0; i < 12 && sp && n < 230; ++i)
    {
      sp = LoadU32(base, sp);
      if (!sp)
      {
        break;
      }
      n += std::snprintf(chain + n, sizeof(chain) - n, " %08X", LoadU32(base, sp - 8));
    }
    Log("%s in an extra draw: %s", what, chain);
  }
} // namespace ao2::decouple

// rand() (sub_82D807A8): with ao2_decouple_debug, who takes numbers inside an
// extra draw (the return addresses of the guest stack) - what may desync.
extern "C" REX_FUNC(__imp__sub_82D807A8);
extern "C" REX_FUNC(sub_82D807A8)
{
  ao2::decouple::LogExtraDrawCall("rand", ctx, base);
  uint32_t tls = ctx.r13.u32 ? ao2::coop::Load32(base, ctx.r13.u32) : 0;
  uint32_t state = tls ? ao2::coop::Load32(base, tls + 4) : 0;
  __imp__sub_82D807A8(ctx, base);
  ao2::coop::NoteRand(ctx, base, state);
}
