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
  // save screen or the character selection). Seeing F13 distinguishes a
  // return from the brief appearance of Campaign Mode during entry.
  void OnTopScreen(bool main_menu, bool save_screen);

  // True while the window is open or the players have their devices.
  bool Active();

  // True while the players have the devices they picked (split-screen on).
  bool Playing();

  // Consume the device selection press through sign-in and until release.
  bool ConsumeJoinA(uint32_t user, bool down);

  // Logging the players' presses: split-screen on, or ended less than 60 s ago.
  bool Diagnose();

  // Any pad poll: player `user` (0 or 1) pressed a button just now.
  void NotePress(uint32_t user);
  // The player who pressed a button last (0 or 1): a menu opened in
  // split-screen (pause, shop) shows that player's button pictures.
  uint32_t LastPresser();

  // Poll on every screen so a timeout can return the devices even after
  // leaving Campaign Mode. True only on Campaign Mode once both players have
  // their devices and player 2 had the time to sign in - the split-screen is
  // to be started (Started() then).
  bool StartDue(bool campaign);
  void Started();
} // namespace ao2::split
