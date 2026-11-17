"""Texts inside the Scaleform movies: DefineEditText initial texts, fonts, ImportAssets.

usage: py tools/loc/gfxtext.py <pkg.xxx> [...]
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg, gfx, gfxfont


def cstr(m, o):
    e = m.index(b'\0', o)
    return m[o:e].decode('utf-8', 'replace'), e + 1


def edit_text(m, o, ln):
    cid = struct.unpack_from('<H', m, o)[0]
    p = o + 2 + gfx.rect_len(m, o + 2)
    f1, f2 = m[p], m[p + 1]; p += 2
    t = {'id': cid}
    if f1 & 0x01: t['font'], t['height'] = struct.unpack_from('<HH', m, p); p += 4
    if f2 & 0x80: t['font_class'], p = cstr(m, p)
    if f1 & 0x04: p += 4
    if f1 & 0x02: p += 2
    if f2 & 0x20: p += 9
    t['var'], p = cstr(m, p)
    if f1 & 0x80: t['text'], p = cstr(m, p)
    t['html'] = bool(f2 & 0x02)
    return t


def walk(m, tags):
    """All tags, recursing into sprites."""
    for code, o, ln in tags:
        yield code, o, ln
        if code == 39:
            sub = []
            p = o + 4
            while p < o + ln:
                h = struct.unpack_from('<H', m, p)[0]; p += 2
                c, l = h >> 6, h & 0x3f
                if l == 0x3f: l = struct.unpack_from('<I', m, p)[0]; p += 4
                sub.append((c, p, l)); p += l
            yield from walk(m, sub)


if __name__ == '__main__':
    for path in sys.argv[1:]:
        p = ue3pkg.Package(path)
        for e in p.exports:
            if p.cls(e) != 'GFxMovieInfo': continue
            d, at = gfx.movie_bytes(p, e)
            m = d[at:]
            print('==', os.path.basename(path), e['name'])
            for code, o, ln in walk(m, gfx.tags(m)):
                if code == 37:
                    t = edit_text(m, o, ln)
                    if t.get('text') or t.get('var'):
                        print('  edit', t)
                elif code == 75:
                    f = gfxfont.parse_font3(m, o, ln)
                    print('  font', f['id'], f['name'], f['n'], ''.join(chr(c) for c in f['codes'])[:80])
                elif code in (57, 71):
                    q = o
                    url, q = cstr(m, q)
                    if code == 71: q += 2
                    n = struct.unpack_from('<H', m, q)[0]; q += 2
                    names = []
                    for _ in range(n):
                        cid = struct.unpack_from('<H', m, q)[0]; nm, q = cstr(m, q + 2); names.append((cid, nm))
                    print('  import', url, names)
