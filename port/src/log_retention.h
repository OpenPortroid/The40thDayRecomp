// Limit old diagnostic logs at startup; never follow links or touch other files.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <vector>
#include <string_view>
#include <windows.h>

namespace ao2
{
  inline bool IsLogDirectory(const std::filesystem::path &path)
  {
    auto attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
  }

  inline bool IsRunFolder(std::wstring_view name)
  {
    // run_YYYYMMDD_HHMMSS, optionally followed by a numeric collision suffix.
    if (name.size() < 19 || !name.starts_with(L"run_") || name[12] != L'_') return false;
    if (name.size() > 19 && (name[19] != L'_' || name.size() == 20)) return false;
    for (size_t i = 4; i < name.size(); ++i)
      if (i != 12 && i != 19 && (name[i] < L'0' || name[i] > L'9')) return false;
    return true;
  }

  inline bool IsGameLog(const std::filesystem::path &path)
  {
    const auto name = path.filename().native();
    for (std::wstring_view prefix : {L"ao40mp_", L"ao40recomp_"})
    {
      if (name.starts_with(prefix) && name.ends_with(L".log") && name.size() > prefix.size() + 4)
        return name.find_first_not_of(L"0123456789", prefix.size()) == name.size() - 4;
    }
    static constexpr std::wstring_view files[] = {
        L"autopilot.log", L"checksum.log", L"console_cmd.log", L"coop_debug.log",
        L"coop_reload.log", L"cutscene_skip.log", L"d3d_constants.log", L"d3d_draw.log",
        L"d3d_packets.log", L"decouple.log", L"decouple_trace.log", L"ea_server.log",
        L"fps_limiter.log", L"frame_time.log", L"interp.log", L"interp_objects.log",
        L"invite.log", L"krnl.log", L"mask_locker.log", L"menu_mouse.log",
        L"mouse_aim.log", L"native_gpu.log", L"net.log", L"openportroid.log",
        L"rand.log", L"render_sync.log", L"resync.log", L"scaleform_guard.log",
        L"scope_present.log", L"scope_view.log", L"steam.log", L"teleport.log",
    };
    return std::find(std::begin(files), std::end(files), name) != std::end(files);
  }

  inline void PruneOldLogs(const std::filesystem::path &root)
  {
    namespace fs = std::filesystem;
    struct File { fs::path path; fs::file_time_type time; uintmax_t size; };
    std::vector<File> files;
    std::error_code ec;
    if (!IsLogDirectory(root)) return;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    while (it != end)
    {
      const auto entry = *it;
      if (it.depth() != 0 || !IsRunFolder(entry.path().filename().native()) || !IsLogDirectory(entry.path()))
        it.disable_recursion_pending();
      auto status = entry.symlink_status(ec);
      if (!ec && fs::is_regular_file(status) && IsGameLog(entry.path()))
      {
        auto time = entry.last_write_time(ec);
        if (!ec)
        {
          auto size = entry.file_size(ec);
          if (!ec) files.push_back({entry.path(), time, size});
        }
      }
      ec.clear();
      it.increment(ec);
      if (ec) break;
    }
    std::sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.time < b.time; });
    uintmax_t total = 0;
    for (const auto &f : files) total += f.size;
    constexpr uintmax_t budget = 100ull * 1024 * 1024;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24 * 14);
    for (const auto &f : files)
    {
      if (f.time >= cutoff && total <= budget) break;
      ec.clear();
      if (fs::remove(f.path, ec)) total -= f.size;
    }
  }
}
