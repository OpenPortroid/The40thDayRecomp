// menu_mouse.h - The mouse in the game's menus (see menu_mouse.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

  // A menu screen is up and the player is not playing (as of the last pad
  // poll), with or without the menus' mouse. Any thread.
  bool MenuUp();

  // Split-screen, the shop up: the player (0 or 1) it is for, read from the
  // game (the controller's WeaponCustomizationManager); -1 otherwise.
  int ShopOwner();

  // Game thread, every poll of player 1 (guest XINPUT_STATE at `state`):
  // notes whether Campaign Mode is on top, and when player 1 has no keyboard
  // (split-screen) takes their A on the split-screen item for the device window.
  void PlayerOnePoll(PPCContext &ctx, uint8_t *base, uint32_t state);

  // Any thread: Campaign Mode was on top at player 1's last poll.
  bool CampaignOnTop();

  // Whether a menu screen (a GFx movie of the screen type) was up at player
  // 1's last pad poll on the game thread; *polled: GetTickCount64 of that poll
  // (old while the game thread loads a level).
  bool ScreenUp(uint64_t *polled);

  // Any thread: the movie name of the menu screen on top at player 1's last
  // pad poll ("AO3Screens.F03_Options"; "" when none).
  std::string TopScreen();

  struct MovieView
  {
    uint32_t address;
    std::string name;
  };

  // Game thread: the GFxMovieViews of the movies playing (menus, HUD).
  std::vector<MovieView> MovieViews(const uint8_t *base);
  bool MovieNamed(const uint8_t *base, uint32_t movie, std::string_view name);
  bool IsMenuMovie(const uint8_t *base, uint32_t movie);

  // The pad button a wheel notch taps on the screen up now instead of the
  // menus' (the shop's parts: left / right), 0 for the menus'. Game thread.
  uint16_t WheelButton(bool up);

  // A wheel notch the screen up now takes itself (the shop's guns: the list
  // scrolls), true if taken: no pad button for it. Game thread.
  bool TakeWheel(bool up);
} // namespace ao2::menumouse
