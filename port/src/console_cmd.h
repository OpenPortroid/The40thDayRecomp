// console_cmd.h - UE3 console commands from outside the game (see console_cmd.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <rex/ppc.h>

namespace ao2::console
{
  // Game thread, once a frame: runs console.txt and the start checkpoint.
  void Poll(PPCContext &ctx, uint8_t *base);
  // Any thread: runs `line` like a console.txt line on the next poll.
  void Queue(std::string line);
  // Game thread: loads a campaign checkpoint (e.g. 02_01) in single player.
  bool LoadCheckpoint(PPCContext &ctx, uint8_t *base, const std::string &name);

  // A command that ran (Queue, console.txt) and what the engine answered.
  struct Entry
  {
    std::string line;
    std::string answer;
    bool ok = false;
  };
  // Any thread: the last commands, oldest first (the debug menu's console).
  std::vector<Entry> History();

  // Any thread: the last URLs the game traveled to (the travel event), oldest
  // first.
  std::vector<std::string> Travels();
} // namespace ao2::console
