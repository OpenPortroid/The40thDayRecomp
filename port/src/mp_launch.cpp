// mp_launch.cpp - Versus (the main menu's "Противостояние") without the game
// closing.
//
// The 40th Day's versus is another program on the disc:
// AO3MPGame-XeReleaseLTCG.xex (its own Unreal Engine build, with its own
// title update .xexp). Picking Versus sets two engine globals - "launch the
// multiplayer game when the engine exits" (0x83750194) and "the engine is
// requested to exit" (0x83750190), sub_824BBEE0 (reached through a function
// pointer) - and the engine's exit (sub_826DF5A8, from the main loop's end)
// passes launch data with XamLoaderSetLaunchData and starts the other
// executable (sub_82E93B78 -> XamLoaderLaunchTitle). The port is only the
// recompiled default.xex: the SDK's XamLoaderLaunchTitle ends the title, so
// the window just closed ("Execution complete" in the log, no crash dump).
//
// Until the multiplayer executable is recompiled as well:
//  - the main menu's Versus press is kept from the game (menu_mouse.cpp; the
//    request made here instead closed the menu for good, a black screen) and
//    the game's own popup says versus is in development (the screen's
//    openPopup), or, if none comes up, the port's window (port_dialog.cpp);
//  - should the engine still get to launching the multiplayer executable
//    (another way to it), the game is started again in a new process (the
//    same command line; it waits for this one to end) instead of vanishing.
#include "mp_launch.h"

#include "console_cmd.h"
#include "game_language.h"
#include "port_dialog.h"

#include <windows.h>

#include <chrono>
#include <cstring>
#include <memory>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_INT32(ao2_relaunch_wait_pid, 0, "Debug",
                     "Internal: the process this one was started by when the game started itself again (it waits "
                     "for that one to end first)");

namespace
{
  // The port's window, when the game's popup did not come up (menu_mouse.cpp).
  void ShowDialog()
  {
    bool ru = ao2::lang::Russian();
    ao2::dialog::Spec spec;
    spec.title = ru ? "ПРОТИВОСТОЯНИЕ" : "VERSUS";
    spec.lines = {
        ru ? "Режим ещё в разработке: это отдельная программа игры,"
           : "Versus is still in development: it is a separate program",
        ru ? "и её перенос пока не закончен." : "of the game, and its port is not finished yet.",
        ru ? "Он появится в одном из следующих обновлений." : "The mode comes in a later update.",
    };
    spec.ok = ru ? "ПОНЯТНО" : "OK";
    ao2::dialog::Show("versus", std::move(spec));
  }

  // Starts this executable again with its command line (minus an earlier
  // --ao2_relaunch_wait_pid), telling it to wait for this process.
  void StartAgain()
  {
    std::wstring line = GetCommandLineW();
    for (size_t at; (at = line.find(L" --ao2_relaunch_wait_pid=")) != std::wstring::npos;)
    {
      size_t end = line.find(L' ', at + 1);
      line.erase(at, end == std::wstring::npos ? std::wstring::npos : end - at);
    }
    line += L" --ao2_relaunch_wait_pid=" + std::to_wstring(GetCurrentProcessId());
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = line;
    if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
      REXLOG_INFO("mp_launch: the multiplayer executable is not ported, the game starts again (pid {})",
                  pi.dwProcessId);
    }
    else
    {
      REXLOG_ERROR("mp_launch: could not start the game again ({})", GetLastError());
    }
  }
} // namespace

namespace ao2::mp
{
  void ShowVersusNotice() { ShowDialog(); }

  std::string VersusPopupTitle()
  {
    return ao2::lang::Russian() ? ao2::lang::GameText("ПРОТИВОСТОЯНИЕ") : "VERSUS";
  }

  std::string VersusPopupMessage()
  {
    return ao2::lang::Russian()
               ? ao2::lang::GameText("Режим «Противостояние» ещё в разработке: это отдельная программа игры, "
                                     "и её перенос пока не закончен. Режим появится в одном из следующих обновлений.")
               : "Versus is still in development: it is a separate program of the game, and its port is not "
                 "finished yet. The mode comes in a later update.";
  }

  void WaitForPreviousProcess()
  {
    int32_t pid = REXCVAR_GET(ao2_relaunch_wait_pid);
    if (pid <= 0)
    {
      return;
    }
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid)))
    {
      WaitForSingleObject(h, 20000);
      CloseHandle(h);
    }
  }
} // namespace ao2::mp

// Versus picked: the engine is asked to exit into the multiplayer executable
// (r4 goes to 0x83750198, the launch's argument; 0x83750194 and 0x83750190 get
// 1 - nothing else). The main menu's Versus press never gets here
// (menu_mouse.cpp keeps it from the game). A checkpoint the port loads from
// the main menu (the debug menu, the console) does: the menu leaving the
// screen runs its highlighted item, Versus too when the cursor was left on it,
// and the game started again instead of loading the level. Ignored then.
// Another way to it ends in the game starting again (below).
extern "C" REX_FUNC(__imp__sub_824BBEE0);
extern "C" REX_FUNC(sub_824BBEE0)
{
  if (ao2::console::CheckpointLoadRecent())
  {
    REXLOG_INFO("mp_launch: the main menu's Versus ran on the port's checkpoint load (caller {:08X}), ignored",
                uint32_t(ctx.lr));
    return;
  }
  REXLOG_INFO("mp_launch: the game asks for the multiplayer executable ({:08X}, caller {:08X}), which is not ported",
              ctx.r4.u32, uint32_t(ctx.lr));
  __imp__sub_824BBEE0(ctx, base);
}

// XLaunchNewImage-like: starts the executable at r3. The multiplayer one is
// not there: the game is started again instead of the window just closing.
extern "C" REX_FUNC(__imp__sub_82E93B78);
extern "C" REX_FUNC(sub_82E93B78)
{
  const char *path = ctx.r3.u32 ? reinterpret_cast<const char *>(base + ctx.r3.u32) : "";
  if (std::strstr(path, "AO3MPGame") != nullptr)
  {
    StartAgain();
  }
  __imp__sub_82E93B78(ctx, base);
}
