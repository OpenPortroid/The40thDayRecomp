"""Scaleform texture fonts: DefineFont3 (codes, advances) and FontTextureInfo (glyph rects).

usage: py tools/loc/gfxfont.py <pkg.xxx>
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg, gfx


class Bits:
    def __init__(s, d, o): s.d, s.o, s.b = d, o, 0
    def u(s, n):
        v = 0
        for _ in range(n):
            byte = s.d[s.o]
            v = (v << 1) | ((byte >> (7 - s.b)) & 1)
            s.b += 1
            if s.b == 8: s.b = 0; s.o += 1
        return v
    def s(s, n):
        v = s.u(n)
        return v - (1 << n) if n and v & (1 << (n - 1)) else v
    def align(s):
        if s.b: s.b = 0; s.o += 1


def parse_font3(m, o, ln):
    end = o + ln
    f = {'at': o}
    f['id'], f['flags'], f['lang'], nl = struct.unpack_from('<HBBB', m, o); o += 5
    f['name'] = m[o:o + nl].rstrip(b'\0').decode('latin1'); o += nl
    n = struct.unpack_from('<H', m, o)[0]; o += 2
    wide_off = f['flags'] & 0x08
    osz = 4 if wide_off else 2
    # Offset table + code table offset (the shapes are empty in texture fonts).
    # (Scaleform's exporter keeps one zero offset when it drops the shapes.)
    o_tab = o
    fmt = '<I' if wide_off else '<H'
    first = struct.unpack_from(fmt, m, o)[0]
    cto = struct.unpack_from(fmt, m, o + (osz if first == 0 else n * osz))[0]
    f['code_at'] = o_tab + cto
    o = f['code_at']
    f['codes'] = list(struct.unpack_from('<%dH' % n, m, o)); o += 2 * n
    f['n'] = n
    if f['flags'] & 0x80:
        f['ascent'], f['descent'], f['leading'] = struct.unpack_from('<hhh', m, o); o += 6
        f['adv_at'] = o
        f['adv'] = list(struct.unpack_from('<%dh' % n, m, o)); o += 2 * n
        b = Bits(m, o); bounds = []
        for i in range(n):
            nb = b.u(5)
            bounds.append((b.s(nb), b.s(nb), b.s(nb), b.s(nb)))
            b.align()
        f['bounds'] = bounds
        o = b.o
        nk = struct.unpack_from('<H', m, o)[0]; o += 2
        f['kern_at'] = o
        f['kern_n'] = nk
    f['end'] = end
    return f


def parse_texinfo(m, o, ln):
    t = {'at': o}
    t['tex_id'], t['format'], nl = struct.unpack_from('<IHB', m, o); o += 7
    t['file'] = m[o:o + nl].decode('latin1'); o += nl
    t['w'], t['h'], t['pad'], t['nominal'], ng = struct.unpack_from('<HHBHH', m, o); o += 9
    t['glyphs_at'] = o
    t['glyphs'] = [struct.unpack_from('<6f', m, o + 24 * i) for i in range(ng)]; o += 24 * ng
    nf = struct.unpack_from('<H', m, o)[0]; o += 2
    t['fonts'] = []
    for _ in range(nf):
        fid, n = struct.unpack_from('<HH', m, o); o += 4
        t['fonts'].append((fid, [struct.unpack_from('<HH', m, o + 4 * i) for i in range(n)])); o += 4 * n
    return t


def fonts_of(m):
    fonts, tex = [], []
    for code, o, ln in gfx.tags(m):
        if code == 75: fonts.append(parse_font3(m, o, ln))
        if code == 1002: tex.append(parse_texinfo(m, o, ln))
    return fonts, tex


if __name__ == '__main__':
    p = ue3pkg.Package(sys.argv[1])
    for e in p.exports:
        if p.cls(e) != 'GFxMovieInfo': continue
        d, at = gfx.movie_bytes(p, e)
        m = d[at:]
        fonts, tex = fonts_of(m)
        print('==', e['name'])
        for f in fonts:
            print(' font', f['id'], f['name'], 'flags %x' % f['flags'], 'n', f['n'], 'asc', f.get('ascent'), f.get('descent'),
                  f.get('leading'), 'kern', f.get('kern_n'))
            print('  codes', ''.join(chr(c) for c in f['codes'] if c >= 32).encode('unicode_escape')[:2000])
            if 'adv' in f:
                print('  adv', f['adv'][:40])
        for t in tex:
            print(' tex', t['file'], t['w'], t['h'], 'pad', t['pad'], 'nominal', t['nominal'], 'glyphs', len(t['glyphs']),
                  [(fid, len(g)) for fid, g in t['fonts']])
            print('  ', t['glyphs'][:3])
