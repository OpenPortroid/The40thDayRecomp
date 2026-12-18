#pragma once

#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace ao2::checkpoints
{
  inline bool ValidId(std::string_view id)
  {
    // The six 00_00..00_05 files target map_vs_world, absent from the campaign.
    return (id.size() == 5 || id.size() == 6) && id[2] == '_' &&
           id.substr(0, 2).find_first_not_of("0123456789") == std::string_view::npos &&
           id.substr(3).find_first_not_of("0123456789") == std::string_view::npos &&
           !(id.size() == 5 && id.starts_with("00_0") && id[4] <= '5');
  }

  namespace fs = std::filesystem;

  template <typename Visit>
  bool VisitRoots(const fs::path &game, const fs::path &user, Visit visit)
  {
    if (visit(game / "AO3Game" / "Checkpoints"))
      return true;
    std::error_code ec;
    auto dlc = user / "0000000000000000" / "454108D8" / "00000002";
    for (fs::directory_iterator it(dlc, ec), end; it != end; it.increment(ec))
      if (it->path().extension() != ".tmp" && it->is_directory(ec) && visit(it->path() / "AO3Game" / "Checkpoints"))
        return true;
    return false;
  }

  inline bool Installed(const fs::path &game, const fs::path &user, std::string_view id)
  {
    return ValidId(id) && VisitRoots(game, user, [&](const fs::path &dir) {
      std::error_code ec;
      return fs::is_regular_file(dir / id, ec);
    });
  }

  inline std::set<std::string> List(const fs::path &game, const fs::path &user)
  {
    std::set<std::string> ids;
    VisitRoots(game, user, [&](const fs::path &dir) {
      std::error_code ec;
      for (fs::directory_iterator it(dir, ec), end; it != end; it.increment(ec))
      {
        const auto name = it->path().filename().u8string();
        std::string id(name.begin(), name.end());
        if (ValidId(id) && it->is_regular_file(ec))
          ids.insert(id);
      }
      return false;
    });
    return ids;
  }

  // Match whole UE3 options only. An ambiguous override must never
  // select different checkpoints on the two co-op machines.
  inline constexpr std::string_view kKey = "CheckpointToLoad=";
  struct Option
  {
    size_t value = std::string_view::npos;
    size_t length = 0;
    bool duplicate = false;
  };

  inline Option FindOption(std::string_view url)
  {
    Option result;
    for (size_t start = 0; start < url.size();)
    {
      size_t end = url.find('?', start);
      auto part = url.substr(start, end - start);
      if (part.size() >= kKey.size() && !_strnicmp(part.data(), kKey.data(), kKey.size()))
      {
        if (result.value != std::string_view::npos)
          return {0, 0, true};
        result = {start + kKey.size(), part.size() - kKey.size()};
      }
      if (end == std::string_view::npos)
        break;
      start = end + 1;
    }
    return result;
  }
} // namespace ao2::checkpoints
