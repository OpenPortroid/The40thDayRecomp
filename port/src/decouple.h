// decouple.h - Rendering decoupled from the simulation (decouple.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::decouple
{
  // Called by the frame sync tick hook (frame_time.cpp) once per game-thread
  // frame, before the tick. True: a render-only frame - skip the tick, no
  // simulation step. False: a simulation step; *sim_dt is its length in
  // seconds when decoupling is on, else 0. *report_dt is the local timing
  // proposal in seconds during an adaptive online session, else 0.
  bool BeginFrame(PPCContext &ctx, uint8_t *base, double *sim_dt, double *report_dt);

  // Length of a simulation step in ms while decoupling is on, else 0.
  double SimPeriodMs();

  // After the frame sync tick of a simulation step (frame_time.cpp), with how
  // long it took: a step that waited for the co-op partner moves the
  // schedule of the next ones (ao2_coop_step_slip).
  void AfterSyncTick(uint8_t *base, double tick_ms, double sim_dt);

  // appSleep (limiter_wait.cpp): inside the sync tick's wait for the
  // partner's input, draws the last state again; true if it did (the sleep
  // is then skipped).
  bool WaitSleep(PPCContext &ctx, uint8_t *base);

  // Interpolation (later stages): whether decoupling is on, the number of
  // the last world tick (changes when a simulation step has run) and how far
  // the frame being drawn is past it, in steps (0..1).
  bool Active();
  uint32_t WorldStep();
  double Alpha();

  // The viewport is currently drawing a world that the game has paused.
  bool DrawingPausedWorld();

  // Draws are arriving too slowly for camera interpolation and prediction.
  bool SlowCameraCadence();

  // Inside a draw-only frame (game thread).
  bool InExtraDraw();

  // With ao2_decouple_debug: logs a call made inside a draw-only frame, with
  // the guest stack's return addresses (what may desync online).
  void LogExtraDrawCall(const char *what, PPCContext &ctx, uint8_t *base);
} // namespace ao2::decouple
