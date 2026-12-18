"""Waits until a running game is in gameplay (instead of sleeping "long enough").

  python waitgame.py <pid> [timeout=180] [--gone]

Gameplay = the first local player's controller ([[GEngine +820]] +64) has a
pawn (+528) and is not in cinematic mode (+544 & 0x80), for 2 s in a row.
--gone waits for the opposite first (a level change that was just asked for
has begun). Prints the seconds waited; exit code 1 on timeout, 2 if the game
ended.
"""
import ctypes
import ctypes.wintypes as wt
import struct
import sys
import time

from guestbase import guest_base
ENGINE = 0x837B7DF4
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]


def u32(h, addr):
    buf = ctypes.create_string_buffer(4)
    n = ctypes.c_size_t()
    if not addr or not k32.ReadProcessMemory(h, guest_base(h) + addr, buf, 4, ctypes.byref(n)) or n.value != 4:
        raise OSError("incomplete guest read")
    return struct.unpack(">I", buf.raw)[0]


def gameplay(h):
    """Return (pawn address, playable), or None for an unreadable sample."""
    try:
        engine = u32(h, ENGINE)
        players = u32(h, engine + 820) if engine else 0
        player = u32(h, players) if players and u32(h, engine + 824) else 0
        controller = u32(h, player + 64) if player else 0
        pawn = u32(h, controller + 528) if controller else 0
        return pawn, bool(pawn) and not (u32(h, controller + 544) & 0x80)
    except OSError:
        return None


def playing(h):
    sample = gameplay(h)
    return sample[1] if sample is not None else None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    pid = int(args[0])
    timeout = float(args[1]) if len(args) > 1 else 180.0
    h = k32.OpenProcess(0x1410, False, pid)
    if not h:
        sys.exit(2)
    start = time.perf_counter()
    want_gone = "--gone" in sys.argv
    since = None
    while time.perf_counter() - start < timeout:
        code = wt.DWORD()
        if not k32.GetExitCodeProcess(h, ctypes.byref(code)) or code.value != 259:
            print("the game ended (exit code %d)" % code.value)
            sys.exit(2)
        now = playing(h)
        if want_gone:
            if now is False:
                want_gone = False
        elif now:
            since = since or time.perf_counter()
            if time.perf_counter() - since >= 2.0:
                print("gameplay after %.0f s" % (time.perf_counter() - start))
                return
        else:
            since = None
        time.sleep(0.25)
    print("no gameplay in %.0f s" % timeout)
    sys.exit(1)


if __name__ == "__main__":
    main()
