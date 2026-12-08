// cyrillic_fonts.h - The game's Scaleform fonts with the Cyrillic letters
// added (see cyrillic_fonts.cpp).
#pragma once

#include <filesystem>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ao2::cyrillic
{
  // fonts_EFIGS_SF.xxx (the font library every menu and the HUD use) with
  // А-я, Ё and ё in its fonts, as an uncompressed package; empty when the
  // package is not the one expected. `dump_dir` (empty: none): the atlases
  // and a sample of each font as BMP.
  std::string BuildFontPackage(const std::string &package, const std::filesystem::path &dump_dir);

  // Reads an inline Xbox 360 texture mip from a named export.
  std::vector<uint8_t> ReadTextureMip(const std::filesystem::path &path, std::string_view name, uint32_t size);
} // namespace ao2::cyrillic
