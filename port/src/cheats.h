// cheats.h - Debug cheats (see cheats.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::cheats
{
  // Game thread, once a frame (game_thread.cpp).
  void Tick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::cheats
