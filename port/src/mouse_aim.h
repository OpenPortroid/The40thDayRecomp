// mouse_aim.h - Native mouse aiming (see mouse_aim.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace rex::ui
{
  class Window;
}

namespace ao2::mouse
{
  // Starts taking mouse movement from the window (UI thread).
  void Attach(rex::ui::Window *window);

  uint16_t WheelDirection(bool held, bool manual_input);
  // Adds movement in mouse counts as if the mouse moved (scripted input).
  void InjectDelta(float dx, float dy);

  // The game updated the look of the player with the keyboard within the
  // last 250 ms: they are playing (not in a menu, a pause or a cutscene).
  bool PlayerInControl();

  // The guest user the keyboard and mouse belong to (rexruntime.dll's
  // rex_input_keyboard_user): 0 unless split-screen gives them to another
  // player, 0xFFFFFFFF when nobody has them; 0 from a runtime without it.
  uint32_t KeyboardUser();

  // In a network game: the PlayerController of this machine's player (both
  // players have one on both machines); 0 if not found.
  uint32_t ThisMachinesController(const uint8_t *base);

  // Right stick from the mouse while native aiming is idle (vehicles, menus,
  // cutscenes). False when there is nothing to add.
  bool TakeStickFallback(int32_t &rx, int32_t &ry);

  // The viewport's pad poll ran (r3 was `viewport`): online, this lockstep
  // frame's mouse turn goes into the frame record. Game thread.
  void AfterPadPoll(PPCContext &ctx, uint8_t *base, uint32_t viewport);

  // Local camera prediction: the mouse turn of `controller` (rotation units)
  // the simulation has not applied yet, for the view drawn at `step`
  // (decouple WorldStep), with `view_fraction` of its turn drawn. False when
  // there is none or the view is not this player's to turn. Game thread.
  bool PredictedTurn(const uint8_t *base, uint32_t controller, uint32_t step, float view_fraction,
                     float &pitch, float &yaw);
} // namespace ao2::mouse
