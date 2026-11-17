// mp_launch.h - Versus without the game closing (see mp_launch.cpp).
#pragma once

#include <string>

namespace ao2::mp
{
  // At start: when the game started itself again, waits for the old process to end.
  void WaitForPreviousProcess();
  // Any thread: the port's window saying versus is in development (when the
  // game's own popup could not be opened, menu_mouse.cpp).
  void ShowVersusNotice();
  // The game's popup for it: title and message as Scaleform takes them (the
  // game's language, Russian in the fonts' slots).
  std::string VersusPopupTitle();
  std::string VersusPopupMessage();
} // namespace ao2::mp
