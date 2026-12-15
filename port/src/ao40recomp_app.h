// ao40recomp - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <cstdio>
#include <cstdlib>

#include <rex/cvar.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/input/input_system.h>
#include <rex/logging.h>
#include <rex/rex_app.h>
#include <rex/runtime.h>
#include <rex/system/gpu_plugin.h>

#include "achievements.h"
#include "action_keys.h"
#include "shooter_keys.h"
#include "aspect_ratio.h"
#include "audio_settings.h"
#include "cutscene_skip.h"
#include "debug_menu.h"
#include "coop_invite.h"
#include "ea_server.h"
#include "mask_locker.h"
#include "game_constants.h"
#include "game_cvars.h"
#include "game_language.h"
#include "gpu/native/native_graphics_system.h"
#include "gpu/native/renderer.h"
#include "hang_watchdog.h"
#include "log_files.h"
#include "log_retention.h"
#include "menu_mouse.h"
#include "mouse_aim.h"
#include "mp_launch.h"
#include "perf_host.h"
#include "steam_net.h"
#include "utils.h"
#include "version.h"

REXCVAR_DECLARE(std::string, ao2_native_gpu);
REXCVAR_DECLARE(std::string, ao2_net_mode);

class Ao40recompApp : public rex::ReXApp
{
public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext &ctx)
  {
    return std::unique_ptr<Ao40recompApp>(new Ao40recompApp(ctx, "ao40recomp",
                                                            PPCImageConfig));
  }

  void OnGuestThreadExit(rex::system::XThread *) override { ao2::mp::FinishSwitch(); }

  void OnPreSetup(rex::RuntimeConfig &config) override
  {
    REXLOG_INFO("Army of Two: The 40th Day port {}", AO40_VERSION);
    if (REXCVAR_GET(ao2_native_gpu) == "on")
    {
      // Native D3D12 renderer: the Xenos emulation plugin is never loaded.
      config.graphics = ao2::gpu::CreateNativeGraphicsSystem();
      return;
    }
    std::string backend = REXCVAR_GET(graphics_backend);
    if (backend != "any" && !config.gpu_plugin.empty())
    {
      config.graphics = rex::system::LoadGpuPlugin(config.gpu_plugin, backend);
      if (!config.graphics)
      {
        REXLOG_WARN("graphics_backend '{}' unavailable, falling back to automatic selection",
                    backend);
      }
    }
  }

  void OnPostLoadXexImage() override
  {
    // --ao2_dump_image=<file>: the loaded executable image (decrypted,
    // decompressed, 0x82000000 up) for tools\fnindex.py and
    // tools\scan_missing_funcs.py, which expect it as tools\image.bin.
    const std::string path = REXCVAR_GET(ao2_dump_image);
    auto *rt = rex::Runtime::instance();
    if (path.empty() || !rt || !rt->virtual_membase())
    {
      return;
    }
    if (FILE *f = std::fopen(path.c_str(), "wb"))
    {
      std::fwrite(rt->virtual_membase() + GameConstants::kImageBase, 1,
                  GameConstants::kImageEnd - GameConstants::kImageBase, f);
      std::fclose(f);
    }
  }

  void OnPostSetup() override
  {
    utils::LoadSettingsFiles();
    rex::cvar::SetFlagByName("log_to_files", "true");
    // After the runtime's own setup, so its filter does not replace ours.
    ao2::hang::InstallCrashHandler();
    MountUtilityDrive();

    // Online co-op: where the game finds EA's (emulated) servers, and the
    // built-in server when this player hosts.
    ao2::ea::Start();
    // Invites (Private Co-op): finds the other players, carries invites.
    ao2::invite::Start();
    // Online over Steam (ao2_net_mode = steam, the Steam client running): Steam players on a virtual LAN,
    // lobbies for hosted games.
    if (REXCVAR_GET(ao2_net_mode) == "steam")
    {
      ao2::steam::Start();
    }
    // The F1 menu's checkpoint list.
    ao2::mp::SetGameRoot(game_data_root());
    ao2::debug::SetGameDataRoot(game_data_root());
    // Custom masks (Masks menu, the five slots under the presets) from
    // <game data>\CustomMasks, served as EA's locker.
    ao2::masks::Start(game_data_root() / "CustomMasks", runtime()->cache_root() / "utility");

    if (window())
    {
      ao2::gpu::SetPresentWindow(window()->GetNativeWindowHandle());
      ao2::aspect::SetWindow(window()->GetNativeWindowHandle());
      if (REXCVAR_GET(ao2_native_gpu) == "on")
      {
        // The frame rate overlay (F2) and the port's windows draw through the
        // native renderer.
        ao2::perf::Attach(window(), static_cast<rex::input::InputSystem *>(runtime()->input_system()));
      }
      ao2::skip::Attach(window());
      ao2::mouse::Attach(window());
      ao2::menumouse::Attach(window());
      ao2::actionkeys::Attach(window());
      ao2::shooterkeys::Attach(window());
      ao2::audio::Attach(window());
      if (!window()->IsFullscreen())
      {
        // The default window (1280x720 logical at the display's DPI) can be
        // larger than the screen, which crops the picture.
        ao2::gpu::FitWindowToMonitor(window()->GetNativeWindowHandle());
      }
    }
    // The keyboard's own keys for what A does (before the game reads its ini).
    ao2::actionkeys::MountInputConfig(runtime());
    // The language; in Russian the text and the fonts with Cyrillic.
    ao2::lang::Install(runtime());
    // The achievements in that language, the installed content's too, and their unlock notice.
    ao2::ach::Setup(runtime()->cache_root());
  }

  // The utility drive (cache:). Signed in online (the modified runtime) the
  // game mounts it (XMountUtilityDrive) and reads its ini files from there;
  // the SDK registers no cache: device, so cache:\ did not resolve at all. It
  // is a folder in the cache root.
  void MountUtilityDrive()
  {
    auto *fs = runtime() ? runtime()->file_system() : nullptr;
    if (!fs)
    {
      return;
    }
    std::filesystem::path dir = runtime()->cache_root() / "utility";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    // Not under \Device\Harddisk0: the SDK's null device there takes every
    // path below it.
    constexpr const char *kMount = "\\UTILITY";
    auto device = std::make_unique<rex::filesystem::HostPathDevice>(kMount, dir, false);
    if (!device->Initialize() || !fs->RegisterDevice(std::move(device)))
    {
      REXLOG_WARN("utility drive: could not mount {}", dir.string());
      return;
    }
    fs->RegisterSymbolicLink("cache:", kMount);
  }

  void OnConfigureLogging(rex::LogConfig &config) override
  {
    // Existing settings may contain the old default (false).
    rex::cvar::SetFlagByName("log_to_files", "true");
    ao2::PruneOldLogs(config.log_dir);
    if (std::filesystem::path("logs") != config.log_dir) ao2::PruneOldLogs("logs");
  }

  void OnConfigurePaths(rex::PathConfig &paths) override
  {
    // The first hook, before the SDK sets up its logs: the previous run's
    // *.log files move to logs\run_<date>_<time>\ instead of being overwritten.
    ao2::KeepPreviousLogs();

    // --game_data_root / REX_GAME_DATA_ROOT still win: this cvar is read
    // before any config file loads, so it's already non-empty here if set.
    if (paths.game_data_root.empty())
    {
      paths.game_data_root = utils::RepoRoot() / "assets";
    }

    // Hardware/rendering settings become the SDK's primary config file, so
    // the in-game Settings overlay's "Save to config" also lands here.
    paths.config_path = utils::SettingsDir() / "hardware.toml";

    // Input mapping lives in its own file, loaded manually below (the SDK
    // only auto-loads the single path above).
    utils::LoadSettingsFiles();

    // The game names the file in each save package after the player (the
    // gamertag's first 3 letters, save:\mey): with a fixed host name the saves
    // stay with the profile (--user_data_root) when the player changes the
    // name. A file left under the current name is copied over once.
    if (rex::cvar::GetFlagByName("save_file_name").empty())
    {
      rex::cvar::SetFlagByName("save_file_name", "player");
      rex::cvar::SetFlagByName("save_file_guest_chars", "3");
    }
  }
};
