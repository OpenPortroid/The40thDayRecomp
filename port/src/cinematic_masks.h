// cinematic_masks.h - The players' masks on the cinematics' Salem and Rios (see cinematic_masks.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::masks
{
  // Game thread, once a frame (game_thread.cpp): while a matinee plays, puts
  // the players' masks on the level's cinematic actors of Salem and Rios.
  void CinematicTick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::masks
