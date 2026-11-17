#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system/gpu_plugin.h>


  void OnConfigurePaths(rex::PathConfig &paths) override
  {
    if (paths.game_data_root.empty())
    {
      paths.game_data_root = utils::RepoRoot() / "assets";
    }
    paths.config_path = utils::SettingsDir() / "hardware.toml";
    if (rex::cvar::GetFlagByName("save_file_name").empty())
    {
      rex::cvar::SetFlagByName("save_file_name", "player");
      rex::cvar::SetFlagByName("save_file_guest_chars", "3");
    }
  }
};
