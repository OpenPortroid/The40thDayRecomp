// shooter_keys.h - Walking, the mouse wheel, aim toggle and the menus' keys (see shooter_keys.cpp).
#pragma once

#include <cstdint>

namespace rex::ui
{
  class Window;
}

namespace ao2::shooterkeys
{
  // Takes the mouse wheel from the window (UI thread).
  void Attach(rex::ui::Window *window);

  // XInputGetState hook (game thread), the keyboard's user: `state` is the
  // guest XINPUT_STATE (big-endian), changed in place.
  void Apply(uint8_t *state);

  // The menus' keys (ao2_menu_key_*) are the keyboard's buttons now: a menu
  // is up. Any thread.
  bool MenuLayer();
} // namespace ao2::shooterkeys
