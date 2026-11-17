"""UE3 Font exports of a cooked package: tagged properties, characters, pages.

usage: py tools/loc/ue3font.py <pkg.xxx> [font name substring]
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg

be32, bes32 = ue3pkg.be32, ue3pkg.bes32


def props(p, d, o):
    """[(name, type, size, array index, value offset)] up to None; returns (list, end)."""
    out = []
    while True:
        name = p.name(be32(d, o), be32(d, o + 4)); o += 8
        if name == 'None':
            return out, o
        typ = p.name(be32(d, o), be32(d, o + 4)); o += 8
        size, idx = be32(d, o), be32(d, o + 4); o += 8
        extra = None
        if typ == 'StructProperty':
            extra = p.name(be32(d, o), be32(d, o + 4)); o += 8
        elif typ == 'BoolProperty':
            # The value: 4 bytes after a tag of size 0 (this engine version).
            extra = be32(d, o); o += 4
        out.append((name, typ, size, idx, o, extra))
        o += size


def main(path, want=''):
    p = ue3pkg.Package(path)
    for i, e in enumerate(p.exports):
        if p.cls(e) != 'Font' or want not in p.path(i + 1):
            continue
        d = p.d
        o = e['off']
        print('==', p.path(i + 1), 'size', e['size'], 'netindex', bes32(d, o))
        pl, end = props(p, d, o + 4)
        for name, typ, size, idx, vo, extra in pl:
            v = ''
            if typ == 'ArrayProperty':
                v = 'count %d' % be32(d, vo)
            elif typ in ('IntProperty', 'FloatProperty'):
                v = struct.unpack_from('>i' if typ == 'IntProperty' else '>f', d, vo)[0]
            elif typ == 'ObjectProperty':
                v = p.obj(bes32(d, vo))
            print('  ', name, typ, size, idx, extra, v)
            if name == 'Characters':
                n = be32(d, vo)
                es = (size - 4) // n if n else 0
                print('    entry size', es, 'first', d[vo + 4:vo + 4 + es * 3].hex())
        print('  native after props:', end - o, 'of', e['size'], d[end:end + 64].hex())


if __name__ == '__main__':
    main(*sys.argv[1:3])
