// cyrillic_fonts_test.cpp - Builds the font package with Cyrillic outside the
// game (src/cyrillic_fonts.cpp), to look at the letters without a launch.
//
// usage: cyrillic_fonts_test <fonts_EFIGS_SF.xxx> <out.xxx> [dump dir]
//        cyrillic_fonts_test --ue3 <Startup_int.xxx> <out.xxx> [dump dir]
// The dump dir gets the atlases (Scaleform) or the UE3 fonts' Latin letters
// against ours, their pages and samples as BMP; tools/loc/fontsample.py
// draws text with a built Scaleform package.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "../src/cyrillic_fonts.h"
#include "../src/ue3_fonts.h"

int main(int argc, char **argv)
{
  bool ue3 = argc > 1 && std::string(argv[1]) == "--ue3";
  if (ue3)
  {
    ++argv;
    --argc;
  }
  if (argc < 3)
  {
    std::fprintf(stderr, "usage: cyrillic_fonts_test <fonts_EFIGS_SF.xxx> <out.xxx> [dump dir]\n");
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  std::string package((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::filesystem::path dump = argc > 3 ? std::filesystem::path(argv[3]) : std::filesystem::path();
  std::string built = ue3 ? ao2::cyrillic::BuildEngineFontPackage(package, dump)
                          : ao2::cyrillic::BuildFontPackage(package, dump);
  if (built.empty())
  {
    std::fprintf(stderr, "the package was not built\n");
    return 1;
  }
  std::ofstream(argv[2], std::ios::binary).write(built.data(), std::streamsize(built.size()));
  std::printf("%zu bytes\n", built.size());
  return 0;
}
