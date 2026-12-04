// log_files.cpp - The previous run's logs are kept, not overwritten.
//
// Every *.log in the working directory (the port's logs and the SDK's
// net.log / krnl.log; each opens its file with "w") is moved at startup,
// before any of them opens, to logs\run_<date>_<time>\, the time of the
// newest of them (when the previous run last wrote). The newest kKeptRuns
// folders stay, older ones are deleted. A file another process still has
// open (a second instance in the same folder) stays where it is.
#include "log_files.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace ao2
{
  namespace
  {
    constexpr size_t kKeptRuns = 30;
    constexpr const char *kRunPrefix = "run_";

    std::string RunFolderName(std::filesystem::file_time_type t)
    {
      auto sys = std::chrono::clock_cast<std::chrono::system_clock>(t);
      std::time_t tt = std::chrono::system_clock::to_time_t(sys);
      std::tm tm{};
      localtime_s(&tm, &tt);
      char name[32];
      std::strftime(name, sizeof(name), "run_%Y%m%d_%H%M%S", &tm);
      return name;
    }

    void DeleteOldRuns(const std::filesystem::path &logs)
    {
      std::error_code ec;
      std::vector<std::filesystem::path> runs;
      for (const auto &e : std::filesystem::directory_iterator(logs, ec))
      {
        if (e.is_directory(ec) && e.path().filename().string().rfind(kRunPrefix, 0) == 0)
        {
          runs.push_back(e.path());
        }
      }
      if (runs.size() <= kKeptRuns)
      {
        return;
      }
      // The names sort by time.
      std::sort(runs.begin(), runs.end());
      for (size_t i = 0; i + kKeptRuns < runs.size(); ++i)
      {
        std::filesystem::remove_all(runs[i], ec);
      }
    }
  } // namespace

  void KeepPreviousLogs()
  {
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    std::filesystem::file_time_type newest{};
    for (const auto &e : std::filesystem::directory_iterator(".", ec))
    {
      if (e.is_regular_file(ec) && e.path().extension() == ".log")
      {
        files.push_back(e.path());
        newest = std::max(newest, e.last_write_time(ec));
      }
    }
    if (files.empty())
    {
      DeleteOldRuns("logs");
      return;
    }
    const std::filesystem::path logs = "logs";
    std::filesystem::path dir = logs / RunFolderName(newest);
    // Two runs within one second: a suffix keeps them apart.
    for (int n = 2; std::filesystem::exists(dir, ec); ++n)
    {
      dir = logs / (RunFolderName(newest) + "_" + std::to_string(n));
    }
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
      return;
    }
    for (const auto &f : files)
    {
      std::filesystem::rename(f, dir / f.filename(), ec);
    }
    if (std::filesystem::is_empty(dir, ec))
    {
      std::filesystem::remove(dir, ec);
    }
    DeleteOldRuns(logs);
  }
} // namespace ao2
