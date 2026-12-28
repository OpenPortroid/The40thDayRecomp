// Versus guest image, sharing the host executable and SDK with the campaign.
#pragma once

#include <memory>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/input/input_system.h>
#include <rex/system/gpu_plugin.h>

#include "log_files.h"
#include "hang_watchdog.h"
#include "ea_server.h"
#include "steam_net.h"
#include "mp_launch.h"
#include "gpu/native/native_graphics_system.h"
#include "gpu/native/renderer.h"
#include "mp_mouse.h"
#include "aspect_ratio.h"
#include "action_keys.h"
#include "shooter_keys.h"
#include "perf_host.h"
#include "mp_ui.h"
#include "audio_settings.h"
#include "game_language.h"
#include "log_retention.h"
#include "utils.h"
#include "utility_drive.h"

REXCVAR_DECLARE(bool, ao2_audio_mute);

class Ao40mpApp : public rex::ReXApp
{
public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext &ctx)
  {
    return std::unique_ptr<Ao40mpApp>(new Ao40mpApp(ctx, "ao40mp", MpImageConfig));
  }

  void OnGuestThreadExit(rex::system::XThread *) override { ao2::ea::FlushGuestProgress(); ao2::mp::FinishSwitch(); }

  void OnPreSetup(rex::RuntimeConfig &config) override
  {
    // Blocking shader preparation can create the D3D12 device before OnPostSetup.
    rex::cvar::LoadConfig(utils::SettingsDir() / "graphics.toml");
    const auto settings = utils::SettingsDir() / "versus.toml";
    if (std::filesystem::exists(settings)) rex::cvar::LoadConfig(settings);
    if (rex::cvar::GetFlagByName("ao2_native_gpu") == "on")
      config.graphics = ao2::gpu::CreateNativeGraphicsSystem(true);
  }

  // The SDK loads game:\default.xex (the campaign executable); this program's
  // code is the multiplayer one's.
  void OnLoadXexImage(std::string &xex_image) override { xex_image = "game:\\AO3MPGame-XeReleaseLTCG.xex"; }

  void OnPostSetup() override
  {
    ao2::hang::InstallCrashHandler();
    utils::LoadSettingsFiles();
    auto settings = utils::SettingsDir() / "versus.toml";
    if (std::filesystem::exists(settings)) rex::cvar::LoadConfig(settings);
    // Older versions stored the SDK mute switch in versus.toml.
    if (rex::cvar::Query<bool>("audio_mute")) {
      REXCVAR_SET(ao2_audio_mute, true);
      rex::cvar::SetFlagByName("audio_mute", "false");
    }
    ao2::audio::Attach(window());
    if (ao2::lang::Russian()) {
      bool fonts = ao2::lang::InstallVersusFonts(runtime());
      REXLOG_INFO("MP options: Cyrillic fonts {}", fonts);
      if (!fonts) rex::cvar::SetFlagByName("ao2_game_language", "en");
    }
    ao2::mp::SetGameRoot(game_data_root());
    ao2::MountUtilityDrive(runtime());
    ao2::actionkeys::MountInputConfig(runtime());
    if (rex::cvar::GetFlagByName("ao2_net_mode") == "lan")
    {
      ao2::ea::Start();
    }
    else
    {
      ao2::mp::ConfigureSteamVersus();
      ao2::steam::Start(true);
      if (ao2::steam::MpRunning())
        ao2::ea::StartServer(false, true);
      else
        REXLOG_WARN("Versus: Steam unavailable, networking disabled");
    }
    if (window())
    {
      ao2::gpu::SetPresentWindow(window()->GetNativeWindowHandle());
      ao2::aspect::SetWindow(window()->GetNativeWindowHandle());
      if (!window()->IsFullscreen())
        ao2::gpu::FitWindowToMonitor(window()->GetNativeWindowHandle());
      if (rex::cvar::GetFlagByName("ao2_native_gpu") == "on")
      {
        ao2::perf::Attach(window(), static_cast<rex::input::InputSystem *>(runtime()->input_system()));
        mp_ui::Attach(window());
      }
      if (rex::cvar::Query<bool>("mnk_mode"))
      {
        ao2::actionkeys::Attach(window());
        ao2::shooterkeys::Attach(window());
        if (rex::cvar::Query<bool>("mnk_mouse")) mp_mouse::Attach(window());
      }
    }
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
    auto settings = utils::SettingsDir() / "versus.toml";
    if (std::filesystem::exists(settings)) rex::cvar::LoadConfig(settings);
    // Saves under the same host name as the campaign game's (ao40recomp_app.h).
    if (rex::cvar::GetFlagByName("save_file_name").empty())
    {
      rex::cvar::SetFlagByName("save_file_name", "player");
      rex::cvar::SetFlagByName("save_file_guest_chars", "3");
    }
  }
};
