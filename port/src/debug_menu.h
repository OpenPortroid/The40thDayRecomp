// debug_menu.h - The F1 menu (see debug_menu.cpp).
#pragma once

#include <cstdint>
#include <filesystem>

#include <rex/ppc.h>

namespace ao2::debug
{
  // Once at startup: where the checkpoints (AO3Game\Checkpoints) and their
  // names (AO3Game\Localization\Coalesced.int) are.
  void SetGameDataRoot(const std::filesystem::path &root);

  // Any thread (the key, UI thread): opens the menu, or closes it when open.
  void Toggle();

  // Game thread, once a frame (game_thread.cpp): the game speed, and the
  // player's figures for the menu while it is open.
  void GameThreadTick(PPCContext &ctx, uint8_t *base);
} // namespace ao2::debug
