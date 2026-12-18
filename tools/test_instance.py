"""Windows process identity for run.py. game.pid remains readable by existing tools."""
import ctypes
from ctypes import wintypes as wt
import json
from pathlib import Path
import tempfile

_kernel = ctypes.WinDLL("kernel32", use_last_error=True)
_kernel.GetProcessTimes.argtypes = [wt.HANDLE] + [ctypes.POINTER(wt.FILETIME)] * 4
_kernel.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
_kernel.OpenProcess.restype = wt.HANDLE
_kernel.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
_kernel.WaitForSingleObject.restype = wt.DWORD
_kernel.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
_kernel.CloseHandle.argtypes = [wt.HANDLE]


def created(handle):
    times = [wt.FILETIME() for _ in range(4)]
    if not _kernel.GetProcessTimes(handle, *times):
        raise ctypes.WinError(ctypes.get_last_error())
    return times[0].dwHighDateTime << 32 | times[0].dwLowDateTime


def record(directory, process):
    directory = Path(directory).resolve()
    identity = {"directory": str(directory), "pid": process.pid, "created": created(int(process._handle))}
    for name, value in (("game.instance", json.dumps(identity)), ("game.pid", str(process.pid))):
        with tempfile.NamedTemporaryFile("w", dir=directory, delete=False, encoding="ascii") as output:
            output.write(value)
        Path(output.name).replace(directory / name)


def stop(directory):
    directory = Path(directory).resolve()
    pid_file = directory / "game.pid"
    identity_file = directory / "game.instance"
    if not pid_file.exists():
        return
    pid = int(pid_file.read_text().strip())
    if not 0 < pid <= 0xffffffff:
        raise ValueError(f"invalid PID in {pid_file}")
    identity = json.loads(identity_file.read_text()) if identity_file.exists() else {}
    # Hold the same handle through verification, termination and wait. Even
    # if Windows reuses a PID it cannot retarget an already open handle.
    handle = _kernel.OpenProcess(0x00101001, False, pid)  # SYNCHRONIZE, QUERY_LIMITED_INFORMATION, TERMINATE
    if not handle:
        error = ctypes.get_last_error()
        if error != 87:  # ERROR_INVALID_PARAMETER: PID is no longer active
            raise ctypes.WinError(error)
    else:
        try:
            if identity != {"directory": str(directory), "pid": pid, "created": created(handle)}:
                raise SystemExit(f"Cannot verify PID {pid} for {directory}. No process stopped.")
            if _kernel.WaitForSingleObject(handle, 0) == 258:  # WAIT_TIMEOUT
                if not _kernel.TerminateProcess(handle, 1) and _kernel.WaitForSingleObject(handle, 0) != 0:
                    raise ctypes.WinError(ctypes.get_last_error())
            if _kernel.WaitForSingleObject(handle, 10000) != 0:
                raise SystemExit(f"PID {pid} did not exit in 10 seconds")
        finally:
            _kernel.CloseHandle(handle)
    if pid_file.read_text().strip() == str(pid):
        pid_file.unlink()
        identity_file.unlink(missing_ok=True)
