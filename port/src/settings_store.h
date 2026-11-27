#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "utils.h"
#include <windows.h>

namespace portsettings
{
  using Values = std::vector<std::pair<std::string, std::string>>;

  // The launcher uses the same mutex for its read-modify-write cycle.
  class WriteLock
  {
    HANDLE handle_ = CreateMutexW(nullptr, FALSE, L"Local\\AO40GameSettings");
    DWORD result_ = handle_ ? WaitForSingleObject(handle_, 500) : WAIT_FAILED;

  public:
    WriteLock() = default;
    WriteLock(const WriteLock &) = delete;
    WriteLock &operator=(const WriteLock &) = delete;
    explicit operator bool() const { return result_ == WAIT_OBJECT_0 || result_ == WAIT_ABANDONED; }
    ~WriteLock()
    {
      if (*this)
        ReleaseMutex(handle_);
      if (handle_)
        CloseHandle(handle_);
    }
  };

  inline bool WriteKeys(const char *file, const Values &keys)
  {
    if (keys.empty())
      return true;
    const WriteLock lock;
    if (!lock)
      return false;

    std::error_code ec;
    const auto dir = utils::SettingsDir();
    std::filesystem::create_directories(dir, ec);
    if (ec)
      return false;

    const auto path = dir / file;
    auto pending = path;
    pending += L".game.tmp";
    std::vector<std::string> lines;
    if (std::filesystem::exists(path, ec))
    {
      std::ifstream in(path, std::ios::binary);
      std::string line;
      while (std::getline(in, line))
      {
        if (!line.empty() && line.back() == '\r')
          line.pop_back();
        lines.push_back(std::move(line));
      }
      if (!in.eof() || in.bad())
        return false;
    }
    else if (ec)
    {
      return false;
    }

    for (const auto &[key, value] : keys)
    {
      bool found = false;
      for (std::string &line : lines)
      {
        const size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos || line.compare(at, key.size(), key) != 0)
          continue;
        const size_t eq = line.find_first_not_of(" \t", at + key.size());
        if (eq == std::string::npos || line[eq] != '=')
          continue;
        const size_t comment = line.find('#', eq + 1);
        line = key + " = " + value + (comment == std::string::npos ? "" : " " + line.substr(comment));
        found = true;
      }
      if (!found)
        lines.push_back(key + " = " + value);
    }

    std::ofstream out(pending, std::ios::binary | std::ios::trunc);
    for (const auto &line : lines)
      out << line << '\n';
    out.close();
    if (out && MoveFileExW(pending.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
      return true;
    std::filesystem::remove(pending, ec);
    return false;
  }

  inline bool SaveChanges(const char *file, const Values &before, Values after)
  {
    std::erase_if(after, [&](const auto &entry) {
      return std::find(before.begin(), before.end(), entry) != before.end();
    });
    return WriteKeys(file, after);
  }
}
