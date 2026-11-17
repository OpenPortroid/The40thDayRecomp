"""Explore UE3 reflection data in a running game (guest memory).

python ue3probe.py <pid> objects <Name> [size]  -> objects named <Name>: class, outer, dump
python ue3probe.py <pid> class <Class>          -> properties of the class and its superclasses (offset, type)
python ue3probe.py <pid> instances <Class> [n]  -> objects of the class (or a subclass)
python ue3probe.py <pid> path <addr>            -> full name of the object at addr
python ue3probe.py <pid> dump <addr> [size]     -> hex/BE dwords of guest memory
Guest virtual memory is at host guest_base() (usually 0x100000000) + address.

UObject: +40 Outer, +44 Name (index into GNames, +48 number), +52 Class;
UStruct +60 SuperField; UProperty +0x64 Offset. GObjObjects 0x83780308,
GNames 0x8376CA34 (TArrays; a name entry's chars at +16).
"""
import ctypes
import ctypes.wintypes as wt
import struct
import sys

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
from guestbase import guest_base
GOBJ = 0x83780308
GNAMES = 0x8376CA34


class Mem:
    def __init__(self, pid):
        self.h = k32.OpenProcess(0x0410, False, pid)
        self.names = {}

    def read(self, addr, size):
        buf = ctypes.create_string_buffer(size)
        n = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.h, guest_base(self.h) + addr, buf, size, ctypes.byref(n)):
            return None
        return buf.raw

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack('>I', b)[0] if b else None

    def name(self, index):
        if index not in self.names:
            entry = self.u32(self.u32(GNAMES) + index * 4) if index < self.u32(GNAMES + 4) else None
            raw = self.read(entry + 16, 128) if entry else None
            self.names[index] = raw.split(b'\0')[0].decode('latin1') if raw else '?'
        return self.names[index]

    def oname(self, o):
        head = self.read(o, 56) if o else None
        if not head:
            return '?'
        index, number = struct.unpack_from('>II', head, 44)
        return self.name(index) + ('_%d' % (number - 1) if number else '')

    def path(self, o):
        parts = []
        while o and len(parts) < 12:
            parts.append(self.oname(o))
            o = self.u32(o + 40)
        return '.'.join(reversed(parts))


def objects(m):
    data, count = m.u32(GOBJ), m.u32(GOBJ + 4)
    raw = m.read(data, count * 4)
    return [o for o in struct.unpack('>%dI' % count, raw) if o]


def dump(m, addr, size=0x80):
    b = m.read(addr, size)
    for off in range(0, size, 16):
        words = struct.unpack_from('>4I', b, off)
        print('  +%03X: %s' % (off, ' '.join('%08X' % w for w in words)))


def find_class(m, objs, name):
    for o in objs:
        if m.oname(o) == name and m.oname(m.u32(o + 52)) == 'Class':
            return o
    sys.exit('no class ' + name)


def chain(m, cls):
    out = []
    while cls and len(out) < 32:
        out.append(cls)
        cls = m.u32(cls + 60)
    return out


def main():
    m = Mem(int(sys.argv[1]))
    cmd = sys.argv[2]
    if cmd == 'objects':
        for o in objects(m):
            if m.oname(o) == sys.argv[3]:
                print('object %08X %s class %s' % (o, m.path(o), m.oname(m.u32(o + 52))))
                dump(m, o, int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x80)
    elif cmd == 'class':
        objs = objects(m)
        supers = chain(m, find_class(m, objs, sys.argv[3]))
        rows = []
        for o in objs:
            outer = m.u32(o + 40)
            if outer in supers:
                kind = m.oname(m.u32(o + 52))
                if kind.endswith('Property'):
                    extra = ' mask %08X' % m.u32(o + 0x80) if kind == 'BoolProperty' else ''
                    rows.append((supers.index(outer), m.u32(o + 0x64), m.oname(o), kind + extra, m.oname(outer)))
        for depth, offset, name, kind, owner in sorted(rows, key=lambda r: (-r[0], r[1])):
            print('+%-5d %-40s %-28s %s' % (offset, name, kind, owner))
    elif cmd == 'instances':
        objs = objects(m)
        cls = find_class(m, objs, sys.argv[3])
        limit = int(sys.argv[4]) if len(sys.argv) > 4 else 20
        for o in objs:
            if cls in chain(m, m.u32(o + 52)):
                print('%08X %s (%s)' % (o, m.path(o), m.oname(m.u32(o + 52))))
                limit -= 1
                if not limit:
                    break
    elif cmd == 'path':
        o = int(sys.argv[3], 16)
        print(m.path(o), '(%s)' % m.oname(m.u32(o + 52)))
    elif cmd == 'dump':
        dump(m, int(sys.argv[3], 16), int(sys.argv[4], 16) if len(sys.argv) > 4 else 0x80)


if __name__ == '__main__':
    main()
