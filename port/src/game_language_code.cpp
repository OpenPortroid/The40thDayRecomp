#include "game_language.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <initializer_list>

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_STRING(ao2_game_language, "auto", "General",
                      "Language of the game: auto (Windows' language when the game has it, else English), en, "
                      "ru (Russian text, English voices), fr, de, es, it (the disc's, text and voices). "
                      "Co-op partners need the same voices: en and ru go together, the others only with "
                      "themselves.");

namespace ao2::lang
{
  const char *Code()
  {
    // The names the cvar takes for each language.
    struct Language
    {
      std::initializer_list<const char *> names;
      const char *code;
    };
    static const Language kLanguages[] = {
        {{"en", "int", "eng", "english"}, "en"},          {{"ru", "rus", "russian"}, "ru"},
        {{"fr", "fra", "french", "francais"}, "fr"},       {{"de", "deu", "ger", "german", "deutsch"}, "de"},
        {{"es", "esn", "spa", "spanish", "espanol"}, "es"}, {{"it", "ita", "italian", "italiano"}, "it"},
    };
    std::string value = REXCVAR_GET(ao2_game_language);
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return char(std::tolower(ch)); });
    for (const Language &language : kLanguages)
      for (const char *name : language.names)
        if (value == name)
          return language.code;
    if (value != "auto")
      REXLOG_WARN("game_language: unknown ao2_game_language '{}', auto", value);
    switch (PRIMARYLANGID(GetUserDefaultUILanguage()))
    {
    case LANG_RUSSIAN:
      return "ru";
    case LANG_FRENCH:
      return "fr";
    case LANG_GERMAN:
      return "de";
    case LANG_SPANISH:
      return "es";
    case LANG_ITALIAN:
      return "it";
    default:
      return "en";
    }
  }
} // namespace ao2::lang
