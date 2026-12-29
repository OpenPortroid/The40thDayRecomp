// menu_settings.h - The port's settings in the game's own options menu (see
// menu_settings.cpp).
#pragma once

#include <cstdint>
#include <string>

#include <rex/ppc.h>

namespace ao2::menusettings
{
  // Game thread, each pad poll: the top menu screen's movie (object 0: no
  // menu up), and whether the left mouse button is held.
  void Tick(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t view, const std::string &name, bool left_held);

  // The cursor at (x, y) on the top menu's stage (`click`: a fresh left
  // click). True when one of the port's items or rows took it: menu_mouse.cpp
  // then leaves it alone.
  bool Mouse(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y, bool click);

  // The game's item of `group` under the cursor on the main menu's options
  // screen, taken by its text rather than its shape (-1: none), or
  // kNotOptionsItems on any other screen or group.
  constexpr int kNotOptionsItems = -1000;
  int OptionsItemAt(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group, int32_t x, int32_t y);

  // The pad state of the player with the keyboard (XINPUT_STATE at guest
  // `state`) after every source of input went into it: the presses the
  // port's items and pages take are handled and removed. Game thread.
  void FilterPad(PPCContext &ctx, uint8_t *base, uint32_t state);
} // namespace ao2::menusettings

namespace ao2::menusettings
{
  bool VersusPauseVisible(uint8_t *base);
  int VersusMaskIndex(PPCContext &ctx, uint8_t *base);
  int QuickMatchIndex(PPCContext &ctx, uint8_t *base, uint8_t *pad, int target, int wheel);
  bool VersusPoll(PPCContext &ctx, uint8_t *base, uint8_t *pad, int x, int y, bool click, int wheel, bool mainVisible, bool optionsVisible, bool threeRows, bool chooseOptions, bool &active);
}
