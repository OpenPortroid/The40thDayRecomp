// ao40mp - Versus: the recompiled multiplayer executable
// (AO3MPGame-XeReleaseLTCG.xex with its title update).
//
// A second program next to ao40recomp.exe, sharing its rexruntime.dll, game
// data, settings and profile. None of the campaign port's hooks apply here:
// they hold the campaign executable's guest addresses.
#pragma once

#include <memory>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system/gpu_plugin.h>

#include "log_files.h"
#include "log_retention.h"
#include "utils.h"

class Ao40mpApp : public rex::ReXApp
{
public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext &ctx)
  {
    return std::unique_ptr<Ao40mpApp>(new Ao40mpApp(ctx, "ao40mp", PPCImageConfig));
  }

  // The GPU: the SDK's Xenos emulation plugin (rexgpu-xenos.dll), picked by
  // the runtime; the campaign port's native renderer is not wired here yet.

  // The SDK loads game:\default.xex (the campaign executable); this program's
  // code is the multiplayer one's.
  void OnLoadXexImage(std::string &xex_image) override { xex_image = "game:\\AO3MPGame-XeReleaseLTCG.xex"; }

  void OnPostSetup() override
  {
    utils::LoadSettingsFiles();
    rex::cvar::SetFlagByName("log_to_files", "true");
  }

  void OnConfigureLogging(rex::LogConfig &config) override
  {
    rex::cvar::SetFlagByName("log_to_files", "true");
    ao2::PruneOldLogs(config.log_dir);
    if (std::filesystem::path("logs") != config.log_dir) ao2::PruneOldLogs("logs");
  }

  void OnConfigurePaths(rex::PathConfig &paths) override
  {
    ao2::KeepPreviousLogs();
    if (paths.game_data_root.empty())
    {
      paths.game_data_root = utils::RepoRoot() / "assets";
    }
    paths.config_path = utils::SettingsDir() / "hardware.toml";
    utils::LoadSettingsFiles();
    // Saves under the same host name as the campaign game's (ao40recomp_app.h).
    if (rex::cvar::GetFlagByName("save_file_name").empty())
    {
      rex::cvar::SetFlagByName("save_file_name", "player");
      rex::cvar::SetFlagByName("save_file_guest_chars", "3");
    }
  }
};
