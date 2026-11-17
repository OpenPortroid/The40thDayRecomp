"""Where the game's guest memory is in the host process: usually 0x100000000, but
the runtime takes 0x200000000 and so on when that range is taken. Found by reading
the game image's data, per process handle; not remembered until it is there.
"""
import ctypes

_kernel32 = ctypes.WinDLL("kernel32")
_kernel32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t,
                                        ctypes.POINTER(ctypes.c_size_t)]
_PROBE = 0x83780308  # GObjObjects, in the image's data
_found = {}


def guest_base(handle):
    if handle in _found:
        return _found[handle]
    buf = ctypes.create_string_buffer(4)
    n = ctypes.c_size_t()
    for i in range(1, 17):
        if _kernel32.ReadProcessMemory(handle, (i << 32) + _PROBE, buf, 4, ctypes.byref(n)):
            _found[handle] = i << 32
            return i << 32
    return 1 << 32
