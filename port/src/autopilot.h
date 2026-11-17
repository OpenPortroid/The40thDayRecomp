// autopilot.h - Debug autopilot: the player runs along a route (see autopilot.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace ao2::autopilot
{
  // Game thread, once a frame (game_thread.cpp): reads autopilot.path, steers.
  void Tick(PPCContext &ctx, uint8_t *base);

  // Pad input of the autopilot, added to the first pad by the XInputGetState
  // hook (input_script.cpp). False while it is off.
  struct Pad
  {
    int16_t lx, ly, rx, ry;
    uint16_t buttons;
    uint8_t lt, rt;  // triggers
    uint32_t packet; // changes whenever the input does
  };
  bool CurrentPad(Pad &pad);

  // The player's own pad buttons and triggers (and keys) as polled, before
  // the autopilot's are added: a recording (ao2_autopilot_record) notes where
  // they were pressed. Any thread.
  void NotePlayerButtons(uint16_t buttons, uint8_t lt, uint8_t rt);
} // namespace ao2::autopilot
