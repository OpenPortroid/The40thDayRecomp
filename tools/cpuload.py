"""CPU use of a running game, whole process and per thread.

  python cpuload.py <pid> [seconds=10] [threads=8]

Prints the process's CPU time over the interval in percent of one core and
the busiest threads (id, percent, start address module if known).
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
TH32CS_SNAPTHREAD = 4
THREAD_QUERY_LIMITED_INFORMATION = 0x0800
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


class THREADENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD),
                ("th32OwnerProcessID", wt.DWORD), ("tpBasePri", wt.LONG), ("tpDeltaPri", wt.LONG),
                ("dwFlags", wt.DWORD)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.OpenThread.restype = wt.HANDLE
k32.OpenProcess.restype = wt.HANDLE
for f in (k32.GetThreadTimes, k32.GetProcessTimes):
    f.argtypes = [wt.HANDLE] + [ctypes.POINTER(wt.FILETIME)] * 4
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.GetThreadDescription.argtypes = [wt.HANDLE, ctypes.POINTER(ctypes.c_wchar_p)]


def ft(t):
    return ((t.dwHighDateTime << 32) | t.dwLowDateTime) / 1e7


def times(func, handle):
    c, e, k, u = wt.FILETIME(), wt.FILETIME(), wt.FILETIME(), wt.FILETIME()
    if not func(handle, c, e, k, u):
        return None
    return ft(k) + ft(u)


def threads(pid):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    entry = THREADENTRY32()
    entry.dwSize = ctypes.sizeof(entry)
    out = {}
    ok = k32.Thread32First(snap, ctypes.byref(entry))
    while ok:
        if entry.th32OwnerProcessID == pid:
            h = k32.OpenThread(THREAD_QUERY_LIMITED_INFORMATION, False, entry.th32ThreadID)
            if h:
                t = times(k32.GetThreadTimes, h)
                name = ctypes.c_wchar_p()
                k32.GetThreadDescription(h, ctypes.byref(name))
                if t is not None:
                    out[entry.th32ThreadID] = (t, name.value or "")
                k32.CloseHandle(h)
        ok = k32.Thread32Next(snap, ctypes.byref(entry))
    k32.CloseHandle(snap)
    return out


def main():
    pid = int(sys.argv[1])
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 10.0
    top = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    proc = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not proc:
        sys.exit("cannot open process %d" % pid)
    p0, t0, start = times(k32.GetProcessTimes, proc), threads(pid), time.perf_counter()
    time.sleep(seconds)
    p1, t1, elapsed = times(k32.GetProcessTimes, proc), threads(pid), time.perf_counter() - start
    print("process %.1f%% of a core over %.1f s" % ((p1 - p0) / elapsed * 100, elapsed))
    rows = sorted(((t1[i][0] - t0[i][0], i, t1[i][1]) for i in t1 if i in t0), reverse=True)
    for used, tid, name in rows[:top]:
        print("  thread %6d %6.1f%%  %s" % (tid, used / elapsed * 100, name))


main()
