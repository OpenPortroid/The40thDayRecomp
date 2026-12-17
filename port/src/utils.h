// utils.h - Utility functions for path handling and config loading
#pragma once

#include <filesystem>

#include <rex/cvar.h>
#include <rex/filesystem.h>

namespace utils
{
  // Find the repository root by walking up from the executable location
  static std::filesystem::path RepoRoot()
  {
    namespace fs = std::filesystem;
    const fs::path exe = rex::filesystem::GetExecutableFolder();
    fs::path dir = exe;
    for (int i = 0; i < 6 && !dir.empty(); ++i)
    {
      // With --game_data_root the release has settings beside the exe,
      // but no local assets. Keep this in sync with Installer.DataRoot.
      if (fs::is_regular_file(dir / "ao40recomp_manifest.toml") ||
          fs::is_directory(dir / "settings") || fs::is_directory(dir / "assets"))
      {
        return dir;
      }
      if (dir == dir.root_path())
        break;
      dir = dir.parent_path();
    }
    return exe;
  }

  // Get the settings directory path
  static std::filesystem::path SettingsDir() { return RepoRoot() / "settings"; }

  // Load all settings files from the settings directory
  static void LoadSettingsFiles()
  {
    namespace fs = std::filesystem;
    fs::path dir = SettingsDir();
    for (const char *file : {"hardware.toml", "mapping.toml", "online.toml", "graphics.toml", "audio.toml"})
    {
      if (fs::path p = dir / file; fs::exists(p))
      {
        rex::cvar::LoadConfig(p);
      }
    }
  }
} // namespace utils
