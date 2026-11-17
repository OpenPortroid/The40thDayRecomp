// ue3_fonts.h - The game's UE3 fonts with the Cyrillic letters (see
// ue3_fonts.cpp).
#pragma once

#include <filesystem>
#include <string>

namespace ao2::cyrillic
{
  // The code of a Russian letter in the game's text and fonts (-1: not a
  // Russian letter). The engine keeps text as UTF-8 and the UE3 fonts have
  // 256 characters: a letter is the Latin-1 character of its Windows-1251
  // byte (К: Ê, C3 8A). Text is measured byte by byte (0x82932980), so the
  // fonts give the lead bytes C2 and C3 no width and each continuation byte
  // the letter's own (ue3_fonts.cpp); В and Е are their Latin look-alikes
  // (their slots C2 and C5 are the lead byte and the byte 85 the engine
  // takes for an ellipsis), Г goes to 83, Ё and ё are Е and е.
  inline int GameSlot(wchar_t ch)
  {
    if (ch == L'В')
      return 'B';
    if (ch == L'Е' || ch == L'Ё')
      return 'E';
    if (ch == L'Г')
      return 0x83;
    if (ch == L'ё')
      ch = L'е';
    if (ch >= 0x410 && ch <= 0x44F)
      return 0xC0 + (ch - 0x410);
    return -1;
  }

  // Startup_int.xxx (00_fonts, EngineFonts: the HUD, the loading screens,
  // the in-game prompts) with А-я, Ё and ё drawn in the Latin-1 slots of its
  // fonts, the same size and kind of package; empty when it is not the one
  // expected. `dump_dir` (empty: none): the fonts' Latin letters against ours
  // and a sample of each as BMP.
  std::string BuildEngineFontPackage(const std::string &package, const std::filesystem::path &dump_dir);

  // The package unpacked and stored again as BuildEngineFontPackage stores it,
  // nothing changed (ao2_ue3_fonts=repack: tells the container from the
  // letters).
  std::string RepackPackage(const std::string &package);

  // Whether those packages are stored compressed whole (ao2_ue3_fonts_store:
  // lzx) or as uncompressed packages (raw).
  bool StoredWhole();
} // namespace ao2::cyrillic
