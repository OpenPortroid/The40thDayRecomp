// game_constants.h - Game-specific constants (Army of Two: The 40th Day, 454108D8)
#pragma once

#include <cstdint>

namespace GameConstants
{
  // From the runtime log: "Function table initialized for module".
  constexpr uint32_t kImageBase = 0x82000000;
  constexpr uint32_t kImageEnd = 0x838C0000;
  constexpr uint32_t kCodeBase = 0x82310000;
  constexpr uint32_t kCodeEnd = 0x836E4D20;
} // namespace GameConstants
