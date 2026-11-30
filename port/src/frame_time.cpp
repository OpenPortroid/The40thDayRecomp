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
// simulation step uses the scheduler's step length offline. Online, the two
// players report ordinary frame times and derive the same step from replay.
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "coop.h"
#include "guest_call.h"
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
  constexpr int32_t kMaxDeltaMs = 100;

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
  bool g_replay_times_valid = true;
  // This player's milliseconds not reported yet.
  double g_carry_ms = 0.0;

  // Only replayed records enter this average, in the same order on both PCs.
  // Smoothing avoids a change in world speed for every late input packet.
  struct OnlineStepHistory
  {
    std::array<int32_t, 8> times{};
    size_t index = 0;
    size_t count = 0;
    int32_t total = 0;

    double Step(double nominal, int32_t pair_ms)
    {
      total += pair_ms - times[index];
      times[index] = pair_ms;
      index = (index + 1) % times.size();
      count = std::min(count + 1, times.size());
      if (count < times.size())
      {
        return nominal;
      }
      const double smooth = double(total) / (2000.0 * times.size());
      // A nominal 60 Hz step is reported as alternating 16 and 17 ms.
      // Leave room for the same quantization error at any nominal rate.
      return smooth > nominal + 0.001 / times.size() ? smooth : nominal;
    }
  } g_online_steps;
  uint32_t g_last_sync_frame = 0xFFFFFFFFu;
} // namespace

namespace ao2::coop
{
  void NoteReplayedFrameMs(uint32_t frame, int32_t ms)
  {
    // An empty record (no frame) carries the console's 33 ms.
    if (g_in_tick && frame != 0xFFFFFFFFu && ms > 0)
    {
      g_replayed_ms += ms;
      ++g_replayed;
      g_replay_times_valid &= ms <= kMaxDeltaMs;
    }
  }
} // namespace ao2::coop

// TU3 frame-sync lead check. The guest divides its latency budget by the
// observed step duration. Repeated waits inflate that duration and shrink
// the window again. Keep at least the window for the scheduled sim rate.
extern "C" REX_FUNC(__imp__sub_82C76248);
extern "C" REX_FUNC(sub_82C76248)
{
  const uint32_t sync = ctx.r3.u32, out = ctx.r4.u32;
  __imp__sub_82C76248(ctx, base);
  const double period = ao2::decouple::SimPeriodMs();
  if (!g_in_tick || period <= 0 || !ao2::coop::InNetworkGame(base))
  {
    return;
  }
  using ao2::guest::LoadU32;
  const int32_t floor_ms = int32_t(LoadU32(base, sync + 72));
  const int32_t ceiling_ms = int32_t(LoadU32(base, sync + 76));
  if (floor_ms < 0 || ceiling_ms < floor_ms || ceiling_ms > 1000)
  {
    return;
  }
  const int64_t latency = int32_t(LoadU32(base, sync + 280));
  const auto budget = std::clamp<int64_t>(latency + 50, floor_ms, ceiling_ms);
  const int32_t needed = int32_t(LoadU32(base, sync + 96)) - int32_t(std::ceil(budget / period));
  if (needed < int32_t(LoadU32(base, out)))
  {
    ao2::guest::StoreU32(base, out, uint32_t(needed));
    ctx.r3.u64 = needed > 0 && int32_t(LoadU32(base, sync + 100)) < needed;
  }
}

extern "C" REX_FUNC(__imp__sub_82C9C510);
extern "C" REX_FUNC(sub_82C9C510)
{
  // The lobby can be created or joined between the frame limiter and the
  // network tick. Set up the shared viewport before lockstep or an extra draw.
  ao2::aspect::UpdateSimulationViewport(base);
  uint32_t delta_addr = ctx.r4.u32;
  double sim_dt = 0.0;
  double report_dt = 0.0;
  double measured = delta_addr ? LoadF64(base, delta_addr) : 0.0;
  bool log = REXCVAR_GET(ao2_frame_time_log) && measured > 0.0;
  if (ao2::decouple::BeginFrame(ctx, base, &sim_dt, &report_dt))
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
  const bool adaptive = online && decoupled && report_dt > 0.0;
  const uint32_t sync_frame = adaptive ? ao2::coop::SyncFrame(base) : 0xFFFFFFFFu;
  if (!adaptive || sync_frame < g_last_sync_frame || sync_frame == 0xFFFFFFFFu)
  {
    g_online_steps = {};
  }
  g_last_sync_frame = sync_frame;
  if ((online && decoupled) || online_fix)
  {
    const double report_seconds = adaptive ? report_dt : decoupled ? sim_dt : std::min(measured, kMaxDeltaSeconds);
    // The game stores int(seconds * 1000) in its ordinary timing field.
    // Carry the fraction and stay half a millisecond above that integer.
    g_carry_ms += report_seconds * 1000.0;
    double report = std::floor(g_carry_ms);
    g_carry_ms -= report;
    StoreF64(base, delta_addr, (report + 0.5) / 1000.0);
  }
  else if (decoupled)
  {
    StoreF64(base, delta_addr, sim_dt);
  }
  g_in_tick = true;
  g_replayed_ms = 0;
  g_replayed = 0;
  g_replay_times_valid = true;
  auto start = std::chrono::steady_clock::now();
  ao2::coop::ResyncBeforeSyncTick(base);
  __imp__sub_82C9C510(ctx, base);
  auto end = std::chrono::steady_clock::now();
  g_in_tick = false;
  // The network tick also pumps lobby events, before the world tick.
  ao2::aspect::UpdateSimulationViewport(base);
  if (decoupled)
  {
    if (adaptive && g_replayed == 2 && g_replay_times_valid)
    {
      sim_dt = g_online_steps.Step(sim_dt, int32_t(g_replayed_ms));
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
