// pgo.cpp - Profile-guided optimization support.
//
// An instrumented build (build.cmd pgo-gen: -fprofile-instr-generate,
// -DAO2_PGO_GENERATE) writes its profile when the file pgo.dump appears in
// the working directory, then deletes the file: test games are closed by
// killing them, which skips the profile runtime's exit handler.
// tools/pgo.py drives the training runs.
#if defined(AO2_PGO_GENERATE)
#include <chrono>
#include <filesystem>
#include <thread>

extern "C" int __llvm_profile_write_file(void);

namespace
{
  struct PgoDumper
  {
    PgoDumper()
    {
      std::thread([] {
        for (;;)
        {
          std::this_thread::sleep_for(std::chrono::seconds(1));
          std::error_code ec;
          if (std::filesystem::exists("pgo.dump", ec))
          {
            __llvm_profile_write_file();
            std::filesystem::remove("pgo.dump", ec);
          }
        }
      }).detach();
    }
  } g_pgo_dumper;
} // namespace
#endif
