// mask_locker.h - Custom masks from a folder, served as EA's locker (see mask_locker.cpp).
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ao2::masks
{
  // The locker's TCP port on 127.0.0.1. The FESL server answers GetLockerURL
  // with it, so every player's game asks its own locker - also a partner whose
  // FESL server runs in the host's game.
  constexpr uint16_t kLockerPort = 18132;

  // Starts the locker (HTTP on 127.0.0.1:kLockerPort) with the masks in
  // `dir` (<game data>\CustomMasks) and writes them into the game's own
  // cache of downloaded masks, `game_cache` (cache:\, the utility drive).
  // Call once at startup, before the game runs.
  void Start(const std::filesystem::path &dir, const std::filesystem::path &game_cache);

  // One locker file: a custom slot's texture or its thumbnail.
  struct File
  {
    std::string name; // "mask<slot+1>_<stamp>", new when the texture changes
    bool thumb = false;
    int slot = 0; // 0-4
    std::shared_ptr<const std::vector<char>> bytes;
  };

  // Any thread: this player's masks as they are in the folder now (the
  // partner's game asks for them, coop_invite.cpp).
  std::vector<File> ReadOwn();

  // A line in mask_locker.log (cinematic_masks.cpp too).
  void LogLine(const std::string &line);
} // namespace ao2::masks
