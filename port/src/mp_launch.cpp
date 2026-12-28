// Both titles use this executable. A fresh process isolates guest address
// spaces and the threads the SDK may leave behind during TerminateTitle.
#include "mp_mode.h"
#include "gpu/native/native_graphics_system.h"
#include <rex/filesystem.h>
#include "mp_launch.h"

#include "console_cmd.h"
#include "game_language.h"
#include "guest_call.h"
#include "port_dialog.h"

#include <windows.h>

#include <mutex>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

namespace
{
  std::filesystem::path game_root;
  std::map<std::string, std::string> campaign_network;
  std::mutex switch_mutex;
  bool switching = false;
  // Published by StartMode before the guest starts its normal title shutdown.
  HANDLE curtain_ready = nullptr, incoming_process = nullptr;
  ULONGLONG switch_start = 0;
  bool StartMode(bool versus)
  {
    std::lock_guard lock(switch_mutex);
    if (switching) return true;
    switch_start = GetTickCount64();
    REXLOG_INFO("mp_launch: switching to {}", versus ? "Versus" : "campaign");
    const auto exe = rex::filesystem::GetExecutablePath();
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    // Only pass settings understood by both titles. Never forward a campaign
    // checkpoint, input script or a previous process's wait argument.
    auto append = [&](const std::wstring &arg) {
      if (arg.find(L'"') != std::wstring::npos) return;
      cmd += L" \"" + arg;
      for (auto i = arg.rbegin(); i != arg.rend() && *i == L'\\'; ++i) cmd += L'\\';
      cmd += L'"';
    };
    if (versus) cmd += L" --versus";
    append(L"--game_data_root=" + game_root.wstring());
    for (const char *key : {"ao2_net_mode", "ao2_coop_host", "ao2_coop_server", "ao2_openportroid_server",
                            "ao2_openportroid_port", "ao2_openportroid_key", "ao2_openportroid_direct",
                            "user_data_root", "cache_root", "ao2_game_language", "ao2_audio_mute",
                            "net_gamertag", "net_bind_ip", "fullscreen", "monitor", "window_width",
                            "window_height", "ao2_native_gpu", "input_player1", "input_player2",
                            "ao2_native_gpu_startup_precompile", "ao2_native_gpu_async_pipelines", "audio_mute"})
    {
      // A blocking campaign launch already prepared Versus. Recheck its marker on switch.
      if (std::string_view(key) == "ao2_native_gpu_startup_precompile" &&
          (rex::cvar::GetFlagSource(key) == rex::cvar::Source::kDefault ||
           (versus && rex::cvar::Query<bool>(key))))
        continue;
      auto saved = campaign_network.find(key);
      auto value = saved == campaign_network.end() ? rex::cvar::GetFlagByName(key) : saved->second;
      if (!value.empty()) append(rex::to_path(std::string("--") + key + "=" + value).wstring());
    }
    cmd += L" --ao2_relaunch_wait_pid=" + std::to_wstring(GetCurrentProcessId());
    HWND game = static_cast<HWND>(ao2::gpu::PresentWindow());
    HANDLE ready = nullptr;
    if (game && GetForegroundWindow() == game && !IsIconic(game))
    {
      ready = CreateEventW(nullptr, TRUE, FALSE, ao2::mp::TransitionEvent(GetCurrentProcessId()).c_str());
    }
    STARTUPINFOW si = {sizeof(si)};
    if (GetEnvironmentVariableW(L"SDL_WINDOW_ACTIVATE_WHEN_SHOWN", nullptr, 0) > 0)
    {
      si.dwFlags = STARTF_USESHOWWINDOW;
      si.wShowWindow = SW_SHOWNOACTIVATE;
    }
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
      const auto error = GetLastError();
      if (ready) CloseHandle(ready);
      REXLOG_ERROR("mp_launch: failed to switch modes ({})", error);
      return false;
    }
    REXLOG_INFO("mp_launch: started {} (pid {})", versus ? "Versus" : "campaign", pi.dwProcessId);
    if (ready)
    {
      // Let the guest shut down while the child loads and fades in its artwork.
      curtain_ready = ready;
      incoming_process = pi.hProcess;
    }
    else
      CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    switching = true;
    return true;
  }

  // The port's window, when the game's popup did not come up (menu_mouse.cpp).
  void ShowDialog()
  {
    bool ru = ao2::lang::Russian();
    ao2::dialog::Spec spec;
    spec.title = ru ? "ПРОТИВОСТОЯНИЕ" : "VERSUS";
    spec.lines = {
        ru ? "Не найдены файлы режима «Противостояние»." : "Versus files are missing.",
        ru ? "Проверьте сборку и файлы AO3MPGame." : "Check the build and AO3MPGame files.",
    };
    spec.ok = ru ? "ПОНЯТНО" : "OK";
    ao2::dialog::Show("versus", std::move(spec));
  }

} // namespace

namespace ao2::mp
{
  void FinishSwitch()
  {
    std::lock_guard lock(switch_mutex);
    if (!switching) return;
    // The guest main thread has exited. Follow the SDK window-close path:
    // TerminateTitle may have left workers holding renderer or heap locks.
    if (curtain_ready)
    {
      HANDLE handles[] = {curtain_ready, incoming_process};
      const auto result = WaitForMultipleObjects(2, handles, FALSE, 3000);
      CloseHandle(curtain_ready);
      CloseHandle(incoming_process);
      if (result != WAIT_OBJECT_0) REXLOG_WARN("mp_launch: transition unavailable ({})", result);
    }
    REXLOG_INFO("mp_launch: previous guest stopped, handoff {} ms", GetTickCount64() - switch_start);
    rex::FlushLogging();
    std::_Exit(0);
  }

  void SetGameRoot(const std::filesystem::path &root) { game_root = root; }

  void ConfigureSteamVersus()
  {
    // The return trip starts a fresh campaign process with its original network settings.
    for (auto key : {"ao2_net_mode", "ao2_coop_host", "ao2_coop_server", "net_gamertag", "net_bind_ip"})
      campaign_network.emplace(key, rex::cvar::GetFlagByName(key));
    rex::cvar::SetFlagByName("ao2_net_mode", "steam");
    rex::cvar::SetFlagByName("ao2_coop_host", "");
    rex::cvar::SetFlagByName("ao2_coop_server", "true");
    rex::cvar::SetFlagByName("net_bind_ip", "");
    rex::cvar::SetFlagByName("net_title_server_ip", "127.0.0.1");
  }

  bool Available()
  {
    std::error_code ec;
    return AO40_HAS_MP && !game_root.empty() &&
           std::filesystem::is_regular_file(game_root / "AO3MPGame-XeReleaseLTCG.xex", ec) &&
           std::filesystem::is_regular_file(game_root / "AO3MPGame-XeReleaseLTCG.xexp", ec) &&
           std::filesystem::is_directory(game_root / "AO3MPGame", ec);
  }

  void ShowVersusNotice() { ShowDialog(); }

  std::string VersusPopupTitle()
  {
    return ao2::lang::Russian() ? ao2::lang::GameText("ПРОТИВОСТОЯНИЕ") : "VERSUS";
  }

  std::string VersusPopupMessage()
  {
    return ao2::lang::Russian()
               ? ao2::lang::GameText("Не найдены файлы режима «Противостояние». Проверьте сборку и файлы AO3MPGame.")
               : "Versus files are missing. Check the build and AO3MPGame files.";
  }

} // namespace ao2::mp

// Campaign TU3: UAO2GFxExternalInterface::execIsSurvivalModeLocked.
// Let Unreal consume the script arguments, then match the unlocked MP menu.
extern "C" REX_FUNC(__imp__sub_82562A60);
extern "C" REX_FUNC(sub_82562A60)
{
  const auto result = ctx.r5.u32;
  __imp__sub_82562A60(ctx, base);
  ao2::guest::StoreU32(base, result, 0);
}

// Leaving the menu for a checkpoint can also run the highlighted item.
extern "C" REX_FUNC(__imp__sub_824BBEE0);
extern "C" REX_FUNC(sub_824BBEE0)
{
  if (ao2::console::CheckpointLoadRecent())
  {
    REXLOG_INFO("mp_launch: the main menu's Versus ran on the port's checkpoint load (caller {:08X}), ignored",
                uint32_t(ctx.lr));
    return;
  }
  REXLOG_INFO("mp_launch: the game asks for the multiplayer executable ({:08X}, caller {:08X})",
              ctx.r4.u32, uint32_t(ctx.lr));
  __imp__sub_824BBEE0(ctx, base);
}

// Restore the campaign if MP is missing or process creation fails.
extern "C" REX_FUNC(__imp__sub_82E93B78);
extern "C" REX_FUNC(sub_82E93B78)
{
  const char *path = ctx.r3.u32 ? reinterpret_cast<const char *>(base + ctx.r3.u32) : "";
  if (std::strstr(path, "AO3MPGame") != nullptr && (!ao2::mp::Available() || !StartMode(true)))
  {
    StartMode(false);
  }
  __imp__sub_82E93B78(ctx, base);
}

#if AO40_HAS_MP
// MP TU3 "Return to campaign" passes default.xex from 0x83387180.
// The disc-error path calls this same wrapper with a null pointer.
extern "C" REX_FUNC(__imp__mp_sub_825AA480);
extern "C" REX_FUNC(mp_sub_825AA480)
{
  const char *path = ctx.r3.u32 ? reinterpret_cast<const char *>(base + ctx.r3.u32) : nullptr;
  if (path && _stricmp(path, "default.xex") == 0)
    StartMode(false);
  __imp__mp_sub_825AA480(ctx, base);
}
#endif
