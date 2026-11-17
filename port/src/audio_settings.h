// audio_settings.h - The port's sound settings (see audio_settings.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace rex::ui
{
  class Window;
}

namespace ao2::audio
{
  // Starts applying the master volume to the output (a small thread);
  // `window` tells whether the game has focus (ao2_audio_background_mute).
  void Attach(rex::ui::Window *window);

  // The volume the port's own sounds play at (the achievement notice): the
  // master volume, 0 when muted. Not the background fade.
  double UiGain();

  // Game thread, once a frame: a moved speech, effects or music slider sends
  // the game's last bus volumes again, moved by it.
  void GameThreadTick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::audio
