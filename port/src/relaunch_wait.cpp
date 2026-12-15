#include "mp_launch.h"

#include <windows.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <cstdlib>

REXCVAR_DEFINE_INT32(ao2_relaunch_wait_pid, 0, "Debug",
                     "Internal: the process this one was started by when the game started itself again (it waits "
                     "for that one to end first)");

namespace ao2::mp
{
  void WaitForPreviousProcess()
  {
    int32_t pid = REXCVAR_GET(ao2_relaunch_wait_pid);
    if (pid <= 0 || DWORD(pid) == GetCurrentProcessId())
    {
      return;
    }
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid)))
    {
      const auto result = WaitForSingleObject(h, 20000);
      CloseHandle(h);
      if (result != WAIT_OBJECT_0)
      {
        REXLOG_ERROR("mp_launch: previous process {} has not stopped, cancelling switch", pid);
        rex::FlushLogging();
        std::_Exit(1);
      }
    }
  }
} // namespace ao2::mp
