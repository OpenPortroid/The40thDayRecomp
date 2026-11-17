// post_effects.h - The game's edge anti-aliasing, depth of field and motion
// blur as settings (see post_effects.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::post
{
  // Game thread, once a frame: sets the post-process effects from the settings.
  void GameThreadTick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::post
