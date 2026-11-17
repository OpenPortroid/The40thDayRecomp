"""Big-endian words of guest memory in a running game.

  python peek.py <pid> <addr_hex>[,+off...] [count]

"0x837BD7CC,+20" reads the pointer at 0x837BD7CC and prints words at that
pointer + 20 (each further ",+off" dereferences again).
"""
import ctypes
import ctypes.wintypes as wt
import struct
import sys

from guestbase import guest_base
k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]


def read(h, addr, size):
    buf = ctypes.create_string_buffer(size)
    got = ctypes.c_size_t()
    if not k32.ReadProcessMemory(h, guest_base(h) + addr, buf, size, ctypes.byref(got)):
        raise OSError("cannot read %08X" % addr)
    return buf.raw


def main():
    pid = int(sys.argv[1])
    path = sys.argv[2].split(",")
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    h = k32.OpenProcess(0x0410, False, pid)
    addr = int(path[0], 16)
    for step in path[1:]:
        addr = struct.unpack(">I", read(h, addr, 4))[0] + int(step, 0)
    words = struct.unpack(">%dI" % count, read(h, addr, 4 * count))
    for i in range(0, count, 4):
        print("%08X: %s" % (addr + 4 * i, " ".join("%08X" % w for w in words[i:i + 4])))


main()
