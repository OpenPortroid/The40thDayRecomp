"""UE3 cooked Xbox 360 packages (.xxx) of The 40th Day: decompress and list.

usage: py tools/loc/ue3pkg.py <pkg.xxx> [out.bin]   -> writes the decompressed package, prints exports

The header (up to the first chunk's uncompressed offset) is stored as is; the
rest is in LZX chunks (compression flag 4): tag 9E2A83C1, block size 0x20000,
total sizes, a (compressed, uncompressed) table per block, then the blocks.
Each block is one XMemCompress stream: frames of 32 KB, each preceded by its
compressed size (2 bytes BE, or FF + 2 bytes uncompressed + 2 bytes compressed).
"""
import os, struct, subprocess, sys, tempfile

UNLZX = os.environ.get('UNLZX', r'C:\aot40\tools_dl\unlzx\unlzx.exe')


def be32(d, o): return struct.unpack_from('>I', d, o)[0]
def bes32(d, o): return struct.unpack_from('>i', d, o)[0]


def strip_frames(block):
    out = bytearray(); i = 0
    while i < len(block):
        if block[i] == 0xFF:
            csz = struct.unpack_from('>H', block, i + 3)[0]; i += 5
        else:
            csz = struct.unpack_from('>H', block, i)[0]; i += 2
        if csz == 0:
            break
        out += block[i:i + csz]; i += csz
    return bytes(out)


def unlzx(raw, usize):
    with tempfile.TemporaryDirectory() as t:
        a, b = os.path.join(t, 'i'), os.path.join(t, 'o')
        open(a, 'wb').write(raw)
        subprocess.run([UNLZX, a, b, str(usize), '131072'], check=True, stdout=subprocess.DEVNULL)
        return open(b, 'rb').read()


class Reader:
    def __init__(s, d, o=0): s.d, s.o = d, o
    def u32(s): v = be32(s.d, s.o); s.o += 4; return v
    def s32(s): v = bes32(s.d, s.o); s.o += 4; return v
    def u64(s): v = struct.unpack_from('>Q', s.d, s.o)[0]; s.o += 8; return v
    def fstr(s):
        n = s.s32()
        if n >= 0:
            v = s.d[s.o:s.o + n][:-1].decode('latin1'); s.o += n
        else:
            v = s.d[s.o:s.o - 2 * n].decode('utf-16-le')[:-1]; s.o += -2 * n
        return v


def header(d):
    r = Reader(d, 4)
    h = {}
    h['version'] = struct.unpack_from('>HH', d, 4); r.o = 8
    h['total_header'] = r.u32(); h['folder'] = r.fstr(); h['flags'] = r.u32()
    h['name_count'], h['name_off'] = r.u32(), r.u32()
    h['export_count'], h['export_off'] = r.u32(), r.u32()
    h['import_count'], h['import_off'] = r.u32(), r.u32()
    h['depends_off'] = r.u32()
    r.o += 16
    gens = r.u32(); r.o += 12 * gens
    h['engine'], h['cooker'] = r.u32(), r.u32()
    h['compression'] = r.u32()
    n = r.u32(); h['chunks'] = [(r.u32(), r.u32(), r.u32(), r.u32()) for _ in range(n)]
    h['chunk_table_end'] = r.o
    return h


def decompress_full(d):
    """A package compressed whole (Startup_int, Engine): one chunk from byte 0."""
    bs, csum, usum = be32(d, 4), be32(d, 8), be32(d, 12)
    nb = (usum + bs - 1) // bs
    o = 16; blocks = []
    for i in range(nb):
        blocks.append((be32(d, o), be32(d, o + 4))); o += 8
    out = bytearray()
    for cs, us in blocks:
        out += unlzx(strip_frames(d[o:o + cs]), us); o += cs
    return bytes(out)


def decompress(d):
    if be32(d, 4) == 0x20000:
        d = decompress_full(d)
    h = header(d)
    if not h['chunks']:
        return d, h
    total = max(u + us for u, us, c, cs in h['chunks'])
    out = bytearray(total)
    out[:h['chunks'][0][0]] = d[:h['chunks'][0][0]]
    for uoff, usize, coff, csize in h['chunks']:
        assert be32(d, coff) == 0x9E2A83C1
        bs = be32(d, coff + 4)
        csum, usum = be32(d, coff + 8), be32(d, coff + 12)
        nb = (usum + bs - 1) // bs
        o = coff + 16; blocks = []
        for i in range(nb):
            blocks.append((be32(d, o), be32(d, o + 4))); o += 8
        u = uoff
        for cs, us in blocks:
            if h['compression'] == 4:
                data = unlzx(strip_frames(d[o:o + cs]), us)
            else:
                raise SystemExit('compression %d' % h['compression'])
            out[u:u + us] = data; u += us; o += cs
    return bytes(out), h


class Package:
    def __init__(s, path):
        cache = os.environ.get('UE3PKG_CACHE')
        hit = cache and os.path.join(cache, os.path.basename(path) + '.bin')
        if hit and os.path.exists(hit) and os.path.getmtime(hit) >= os.path.getmtime(path):
            s.d = open(hit, 'rb').read(); s.h = header(s.d)
        else:
            s.d, s.h = decompress(open(path, 'rb').read())
            if hit:
                os.makedirs(cache, exist_ok=True)
                open(hit, 'wb').write(s.d)
        d = s.d; h = s.h
        r = Reader(d, h['name_off']); s.names = []
        for _ in range(h['name_count']):
            s.names.append(r.fstr()); r.u64()
        r = Reader(d, h['import_off']); s.imports = []
        for _ in range(h['import_count']):
            cp = s.name(r.u32(), r.u32()); cl = s.name(r.u32(), r.u32())
            outer = r.s32(); nm = s.name(r.u32(), r.u32())
            s.imports.append(dict(class_pkg=cp, class_name=cl, outer=outer, name=nm))
        r = Reader(d, h['export_off']); s.exports = []
        for _ in range(h['export_count']):
            e = dict(cls=r.s32(), sup=r.s32(), outer=r.s32())
            e['name'] = s.name(r.u32(), r.u32()); e['archetype'] = r.s32()
            e['flags'] = r.u64(); e['size'] = r.u32(); e['off'] = r.u32()
            nc = r.u32(); r.o += 12 * nc
            e['export_flags'] = r.u32()
            ng = r.u32(); r.o += 4 * ng
            r.o += 16
            s.exports.append(e)

    def name(s, i, n):
        v = s.names[i] if i < len(s.names) else '?%d' % i
        return v if n == 0 else '%s_%d' % (v, n - 1)

    def obj(s, i):
        if i > 0: return s.exports[i - 1]['name']
        if i < 0: return s.imports[-i - 1]['name']
        return 'None'

    def cls(s, e): return 'Class' if e['cls'] == 0 else s.obj(e['cls'])

    def path(s, i):
        parts = []
        while i:
            if i > 0: e = s.exports[i - 1]; parts.append(e['name']); i = e['outer']
            else: e = s.imports[-i - 1]; parts.append(e['name']); i = e['outer']
        return '.'.join(reversed(parts))

    def data(s, e): return s.d[e['off']:e['off'] + e['size']]


if __name__ == '__main__':
    p = Package(sys.argv[1])
    if len(sys.argv) > 2:
        open(sys.argv[2], 'wb').write(p.d)
    print(p.h['version'], 'names', len(p.names), 'exports', len(p.exports), 'imports', len(p.imports))
    for i, e in enumerate(p.exports):
        print(i + 1, p.cls(e), p.path(i + 1), hex(e['off']), e['size'])
