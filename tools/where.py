"""Where the first local player's pawn is in a running game (its Location),
printed as a ready console.txt line.

  python where.py <pid>

GEngine [0x837B7DF4] +820 players[0] -> PlayerController +64 -> Pawn +528 ->
Location +240 (three floats).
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


def main():
    h = k32.OpenProcess(0x10, False, int(sys.argv[1]))  # PROCESS_VM_READ
    if not h:
        sys.exit("cannot open the process")

    def read(addr, size):
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        if not addr or not k32.ReadProcessMemory(h, guest_base(h) + addr, buf, size, ctypes.byref(got)):
            sys.exit("cannot read %08X" % addr)
        return buf.raw

    def u32(addr):
        return struct.unpack(">I", read(addr, 4))[0]

    engine = u32(0x837B7DF4)
    player = u32(u32(engine + 820))
    pawn = u32(u32(player + 64) + 528)
    x, y, z = struct.unpack(">3f", read(pawn + 240, 12))
    print("pawn %08X" % pawn)
    print("teleport %.0f %.0f %.0f" % (x, y, z))


main()
