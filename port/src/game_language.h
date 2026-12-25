// game_language.h - The game's language; Russian text (see game_language.cpp).
#pragma once

#include <string>

namespace rex
{
  class Runtime;
}

namespace ao2::lang
{
  // "en", "ru", "fr", "de", "es" or "it" (ao2_game_language; auto: Windows'
  // language when the game has it).
  const char *Code();
  bool Russian();
  // UTF-8 Russian as the game's fonts take it (each letter the Latin-1
  // character of its slot, in UTF-8), for text set through Scaleform.
  std::string GameText(const std::string &utf8);

  // Sets the console's language and, in Russian, mounts the Russian text and
  // fonts over the game's files. Before the game starts.
  bool InstallVersusFonts(rex::Runtime *runtime);
  void Install(rex::Runtime *runtime);
} // namespace ao2::lang
