// menu_mouse.h - The mouse in the game's menus (see menu_mouse.cpp).
#pragma once

#include <cstdint>

#include <rex/ppc.h>

namespace rex::ui
{
  class Window;
}

namespace ao2::menumouse
{
  // The window the cursor is in.
  void Attach(rex::ui::Window *window);

  // XInputGetState of the player with the keyboard returned the pad state at
  // guest `state` (ctx.r3 = its result): the menus take the mouse and Esc
  // from there. Does nothing on a thread other than the game thread.
  void OnPadPoll(PPCContext &ctx, uint8_t *base, uint32_t state);
  // Game thread, once a frame (game_thread.cpp): the thread the movies are
  // touched on.
  void GameThreadTick();

} // namespace ao2::menumouse
