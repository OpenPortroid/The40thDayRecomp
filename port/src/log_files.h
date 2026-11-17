// log_files.h - The port's own log files (*.log in the working directory).
//
// One setting turns every log file off: log_to_files (SDK cvar, category
// "Log", settings/hardware.toml; default false). It also covers the SDK's
// logs (logs/armyoftworecomp_NNN.log, net.log, krnl.log). Read when a log is
// first opened, so a change applies after a restart. Debug dumps a flag or
// trigger file asks for (capture/, frame_trace.txt, sync_dump.bin, ...) are
// not logs and stay as they are.
#pragma once

#include <cstdio>

#include <rex/cvar.h>

namespace ao2
{
  // The log file, or nullptr when log files are off (every caller already
  // copes with a log that could not be opened).
  inline FILE *OpenLogFile(const char *path, const char *mode = "w")
  {
    return REXCVAR_QUERY(bool, log_to_files) ? std::fopen(path, mode) : nullptr;
  }

  // Moves the previous run's *.log files to logs\run_<date>_<time>\ (see
  // log_files.cpp). Called once at startup, before any log opens.
  void KeepPreviousLogs();
} // namespace ao2
