// log_files.cpp - The previous run's logs are kept, not overwritten.
//
// Each known game log in the working directory (the port's logs and the SDK's
// net.log / krnl.log; each opens its file with "w") is moved at startup,
// before any of them opens, to logs\run_<date>_<time>\, the time of the
// newest of them (when the previous run last wrote). The newest kKeptRuns
// folders stay, older ones are deleted. A file another process still has
// open (a second instance in the same folder) stays where it is.
#include "log_files.h"
#include "log_retention.h"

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
      if (!IsLogDirectory(logs)) return;
      std::vector<std::filesystem::path> runs;
      for (std::filesystem::directory_iterator iter(logs, ec), end; iter != end; iter.increment(ec))
      {
        const auto &e = *iter;
        if (IsRunFolder(e.path().filename().native()) && IsLogDirectory(e.path()))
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
        if (!IsLogDirectory(runs[i])) continue;
        std::filesystem::directory_iterator it(runs[i], ec), end;
        for (; it != end; it.increment(ec))
        {
          if (IsGameLog(it->path()) && std::filesystem::is_regular_file(it->symlink_status(ec)))
            std::filesystem::remove(it->path(), ec);
        }
        // Only remove empty directories. Leave user files in place.
        std::filesystem::remove(runs[i], ec);
      }
    }
  } // namespace

  void KeepPreviousLogs()
  {
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    std::filesystem::file_time_type newest{};
    for (std::filesystem::directory_iterator iter(".", ec), end; iter != end; iter.increment(ec))
    {
      const auto &e = *iter;
      if (IsGameLog(e.path()) && std::filesystem::is_regular_file(e.symlink_status(ec)))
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
    if (std::filesystem::exists(logs, ec) && !IsLogDirectory(logs)) return;
    std::filesystem::path dir = logs / RunFolderName(newest);
    // Two runs within one second: a suffix keeps them apart.
    for (int n = 2; !std::filesystem::create_directories(dir, ec); ++n)
    {
      if (ec) return;
      dir = logs / (RunFolderName(newest) + "_" + std::to_string(n));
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
