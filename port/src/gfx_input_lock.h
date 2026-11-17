// gfx_input_lock.h - see gfx_input_lock.cpp.
#pragma once

#include <mutex>

namespace ao2::gfx
{
  // Held by the viewport's pad poll and by the close of every GFx movie.
  // Empty (locks nothing) when ao2_gfx_input_lock is off.
  std::unique_lock<std::recursive_mutex> InputLock();
} // namespace ao2::gfx
