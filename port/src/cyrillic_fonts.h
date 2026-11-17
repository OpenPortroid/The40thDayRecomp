// cyrillic_fonts.h - The game's Scaleform fonts with the Cyrillic letters
// added (see cyrillic_fonts.cpp).
#pragma once

#include <filesystem>
#include <string>

namespace ao2::cyrillic
{
  // fonts_EFIGS_SF.xxx (the font library every menu and the HUD use) with
  // А-я, Ё and ё in its fonts, as an uncompressed package; empty when the
  // package is not the one expected. `dump_dir` (empty: none): the atlases
  // and a sample of each font as BMP.
  std::string BuildFontPackage(const std::string &package, const std::filesystem::path &dump_dir);
} // namespace ao2::cyrillic
