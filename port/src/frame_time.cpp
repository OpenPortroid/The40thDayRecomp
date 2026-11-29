// frame_time.cpp - Game speed above 30 FPS.
//
// The frame sync tick (sub_82C9C510, r3 = frame sync object, r4 = the
// engine's DeltaSeconds as a double) replaces the frame's delta time with its
// own: [+232] whole milliseconds, an average of the frame times the players
// feed it - or a fixed 33 ms while no game is running. Made for 30 FPS (the
// console's rate): above it the whole milliseconds alone change the speed
// (8.33 ms at 120 FPS counts as 8), and whatever else gets into the average
// changes it more.
//
// Single player: the engine's own measured delta time (exact: it sums to the
// real time) is put back after the tick.
//
// Online co-op: both machines must step the simulation by the same amount.
// Each player's frame record carries that player's frame time (whole ms of
// the tick's input delta, record +56; the lockstep frame at +52), and [+232]
// averages the records the tick replays - among them empty ones (frame -1,
// 33 ms; 72 of 400 in a test), so the game ran x1.1 - x1.4 fast at 80-120
// FPS. Instead:
//  - the time this player feeds is the measured one in whole ms with the
//    fraction carried into the next frame, so the reports sum to the real
//    time (truncating each lost up to 1 ms a frame);
//  - the step is the mean of the times of the non-empty records the tick
//    replayed (mouse_aim.cpp's replay hook): the same records on both
//    machines, so the same step.
//
// With ao2_decouple (decouple.cpp) render-only frames skip the tick, and a
// simulation step uses the scheduler's step length offline. Online, the
// shared nominal step can be extended using the two replayed timing reports.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "coop.h"
#include "decouple.h"

REXCVAR_DEFINE_BOOL(ao2_frame_time_fix, true, "Gameplay",
                    "Single player: the game advances by the measured frame time (the same speed at any frame rate)");
REXCVAR_DEFINE_BOOL(ao2_coop_frame_time_fix, true, "Online",
                    "Online co-op: the game advances by the players' reported frame times (the same speed at any "
                    "frame rate); both players need the same setting");
REXCVAR_DEFINE_BOOL(ao2_frame_time_log, false, "Debug",
                    "Log measured and game frame times, a line a second (frame_time.log)");

namespace
{
  // A frame after a load or a hitch: at most this long (the game's own
  // smoothing would have spread it out).
  constexpr double kMaxDeltaSeconds = 0.1;
  // The compact frame serializer (sub_82C69030) writes +56 as an unsigned
  // byte. Reserve 128..228 for adaptive milliseconds above the nominal step.
  constexpr int32_t kAdaptiveTimeTag = 128;
  constexpr int32_t kMaxExtraMs = 100;

  double LoadF64(const uint8_t *base, uint32_t addr)
  {
    uint64_t v;
    std::memcpy(&v, base + addr, 8);
    return std::bit_cast<double>(std::byteswap(v));
  }
  void StoreF64(uint8_t *base, uint32_t addr, double d)
  {
    uint64_t v = std::byteswap(std::bit_cast<uint64_t>(d));
    std::memcpy(base + addr, &v, 8);
  }

  // Sums of both clocks: their ratio is how fast the game would have run.
  // Online also the records the ticks took the step from.
  void Log(double measured, double game, bool fixed, int32_t records)
  {
    static FILE *log = std::fopen("frame_time.log", "w");
    static double sum_measured = 0.0, sum_game = 0.0;
    static int frames = 0, sum_records = 0;
    sum_measured += measured;
    sum_game += game;
    sum_records += records;
    ++frames;
    if (log && sum_measured >= 1.0)
    {
      std::fprintf(log, "frames %d measured %.4f s game %.4f s speed x%.3f%s", frames, sum_measured, sum_game,
                   sum_game / sum_measured, fixed ? " (fixed)" : "");
      if (sum_records)
      {
        std::fprintf(log, " records %d", sum_records);
      }
      std::fprintf(log, "\n");
      std::fflush(log);
      sum_measured = sum_game = 0.0;
      frames = sum_records = 0;
    }
  }

  // Online: frame times of the records replayed in the current tick (game
  // thread only).
  bool g_in_tick = false;
  int64_t g_replayed_ms = 0;
  int32_t g_replayed = 0;
  uint32_t g_adaptive_frame = 0;
  int32_t g_adaptive_records = 0;
  int32_t g_extra_sum_ms = 0;
  bool g_adaptive_frames_match = true;
  // This player's milliseconds not reported yet.
  double g_carry_ms = 0.0;
  double g_extra_carry_ms = 0.0;
} // namespace

namespace ao2::coop
{
  int32_t NoteReplayedFrameMs(uint32_t frame, int32_t ms)
  {
    const bool adaptive = ms >= kAdaptiveTimeTag && ms <= kAdaptiveTimeTag + kMaxExtraMs;
    if (adaptive)
    {
      const int32_t extra = ms - kAdaptiveTimeTag;
      if (g_in_tick && frame != 0xFFFFFFFFu)
      {
        if (g_adaptive_records == 0)
        {
          g_adaptive_frame = frame;
        }
        g_adaptive_frames_match &= g_adaptive_frame == frame;
        ++g_adaptive_records;
        g_extra_sum_ms += extra;
      }
      const double nominal = ao2::decouple::SimPeriodMs();
      ms = std::min(int32_t(nominal > 0.0 ? nominal : 1000.0 / 30.0) + extra, kMaxExtraMs);
    }
    // An empty record (no frame) carries the console's 33 ms.
    if (g_in_tick && frame != 0xFFFFFFFFu && ms > 0)
    {
      g_replayed_ms += ms;
      ++g_replayed;
    }
    return ms;
  }
} // namespace ao2::coop

extern "C" REX_FUNC(__imp__sub_82C9C510);
extern "C" REX_FUNC(sub_82C9C510)
{
  // The lobby can be created or joined between the frame limiter and the
  // network tick. Set up the shared viewport before lockstep or an extra draw.
  ao2::aspect::UpdateSimulationViewport(base);
  uint32_t delta_addr = ctx.r4.u32;
  double measured = delta_addr ? LoadF64(base, delta_addr) : 0.0;
  bool log = REXCVAR_GET(ao2_frame_time_log) && measured > 0.0;
  double sim_dt = 0.0;
  double extra_ms = -1.0;
  if (ao2::decouple::BeginFrame(ctx, base, &sim_dt, &extra_ms))
  {
    if (log)
    {
      Log(measured, 0.0, true, 0);
    }
    return;
  }
  bool online = ao2::coop::InNetworkGame(base);
  bool online_fix = online && REXCVAR_GET(ao2_coop_frame_time_fix) && measured > 0.0;
  bool decoupled = delta_addr && sim_dt > 0.0;
  if (online && decoupled && extra_ms >= 0.0)
  {
    g_extra_carry_ms += extra_ms;
    const double extra = std::floor(g_extra_carry_ms);
    g_extra_carry_ms -= extra;
    StoreF64(base, delta_addr, (kAdaptiveTimeTag + extra + 0.5) / 1000.0);
  }
  else if (online && decoupled)
  {
    // ao2_decouple online: this player reports the fixed step, with the
    // carried fraction as below.
    g_carry_ms += sim_dt * 1000.0;
    double report = std::floor(g_carry_ms);
    g_carry_ms -= report;
    StoreF64(base, delta_addr, (report + 0.5) / 1000.0);
  }
  else if (decoupled)
  {
    StoreF64(base, delta_addr, sim_dt);
  }
  else if (online_fix)
  {
    // The tick reports int(delta * 1000) ms: give it the measured time with
    // the carried fraction, a half millisecond above the whole number it is
    // to report.
    g_carry_ms += std::min(measured, kMaxDeltaSeconds) * 1000.0;
    double report = std::floor(g_carry_ms);
    g_carry_ms -= report;
    StoreF64(base, delta_addr, (report + 0.5) / 1000.0);
  }
  g_in_tick = true;
  g_replayed_ms = 0;
  g_replayed = 0;
  g_adaptive_records = 0;
  g_extra_sum_ms = 0;
  g_adaptive_frames_match = true;
  auto start = std::chrono::steady_clock::now();
  ao2::coop::ResyncBeforeSyncTick(base);
  __imp__sub_82C9C510(ctx, base);
  auto end = std::chrono::steady_clock::now();
  g_in_tick = false;
  // The network tick also pumps lobby events, before the world tick.
  ao2::aspect::UpdateSimulationViewport(base);
  if (decoupled)
  {
    // Both players must have sent an adaptive report for this replay frame.
    // Lockstep makes their long-term tick rates equal even when their render
    // rates differ. Averaging their proposals avoids double-counting jitter.
    if (online && g_replayed == 2 && g_adaptive_records == 2 && g_adaptive_frames_match)
    {
      sim_dt = std::min(sim_dt + g_extra_sum_ms / 2000.0, kMaxDeltaSeconds);
    }
    // Apply the scheduler's delta after the sync tick overwrites it.
    ao2::decouple::AfterSyncTick(base, std::chrono::duration<double, std::milli>(end - start).count(), sim_dt);
    StoreF64(base, delta_addr, sim_dt);
    if (log)
    {
      Log(measured, sim_dt, true, g_replayed);
    }
    return;
  }
  if (!delta_addr || !(measured > 0.0))
  {
    return;
  }
  bool fix = REXCVAR_GET(ao2_frame_time_fix) && !online;
  bool online_step = online_fix && g_replayed > 0;
  if (online_step)
  {
    double step = double(g_replayed_ms) / double(g_replayed) / 1000.0;
    StoreF64(base, delta_addr, std::min(step, kMaxDeltaSeconds));
  }
  if (fix)
  {
    StoreF64(base, delta_addr, std::min(measured, kMaxDeltaSeconds));
  }
  if (log)
  {
    Log(measured, LoadF64(base, delta_addr), fix || online_step, g_replayed);
  }
}
