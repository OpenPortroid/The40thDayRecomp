"""Keeps a test game's windows at the bottom of the z-order, never active.

  python bgwindow.py <pid>

Started by run.py next to every test window. Once a second, until the process
ends, its visible top-level windows go under every other window
(HWND_BOTTOM, SWP_NOACTIVATE): the game keeps rendering (not minimized), the
user's windows stay on top and keep the focus.
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time

user32 = ctypes.WinDLL("user32", use_last_error=True)
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
EnumProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.EnumWindows.argtypes = [EnumProc, wt.LPARAM]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
user32.GetForegroundWindow.restype = wt.HWND
k32.OpenProcess.restype = wt.HANDLE
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]

HWND_BOTTOM = wt.HWND(1)
SWP_NOSIZE, SWP_NOMOVE, SWP_NOACTIVATE = 0x1, 0x2, 0x10
SYNCHRONIZE = 0x00100000


def windows_of(pid):
    found = []

    def cb(hwnd, _):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(EnumProc(cb), 0)
    return found


def main():
    pid = int(sys.argv[1])
    proc = k32.OpenProcess(SYNCHRONIZE, False, pid)
    if not proc:
        return
    while k32.WaitForSingleObject(proc, 0) != 0:  # WAIT_OBJECT_0: the game ended
        for hwnd in windows_of(pid):
            user32.SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE)
        time.sleep(1.0)


main()
