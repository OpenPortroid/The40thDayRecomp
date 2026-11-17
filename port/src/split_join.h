// split_join.h - The campaign's split-screen: who plays with what (see split_join.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ao2::split
{
  // Game thread, A on Campaign Mode (F02_Campaign) with the items' labels in
  // the highlight group's order: true if the selected one is the split-screen
  // item (the press is then the window's, kept from the game).
  bool TakePress(int selection, const std::vector<std::string> &labels);

  // Game thread, player 1's every poll: whether the main menu or Campaign
  // Mode is the top screen (out of the split-screen's way: backed out of the
  // save screen or the character selection). Up for 3 s on end (not the moment between two screens: Campaign
  // Mode -> the save screen showed it, and signing player 2 out there sent
  // the game back to the title screen), the devices go back to the usual
  // assignment.
  void OnTopScreen(bool main_menu);

  // True while the window is open or the players have their devices.
  bool Active();

  // True while the players have the devices they picked (split-screen on).
  bool Playing();

  // Logging the players' presses: split-screen on, or ended less than 60 s ago.
  bool Diagnose();

  // Any pad poll: player `user` (0 or 1) pressed a button just now.
  void NotePress(uint32_t user);
  // The player who pressed a button last (0 or 1): a menu opened in
  // split-screen (pause, shop) shows that player's button pictures.
  uint32_t LastPresser();

  // Player 1's poll with Campaign Mode on top: true once both players have
  // their devices and player 2 had the time to sign in - the split-screen is
  // to be started (Started() then).
  bool StartDue();
  void Started();
} // namespace ao2::split
