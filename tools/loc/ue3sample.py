"""Text drawn with the UE3 fonts of a package by their native Characters (as the engine reads them).

usage: py tools/loc/ue3sample.py <Startup_int.xxx> <out.png> <font name>... -- <text>...

Russian letters go to the Latin-1 codes of their Windows-1251 bytes (Е as E),
as game_language.cpp writes them.
"""
import os, struct, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg, ue3font, xtex


def codes(text):
    out = []
    for ch in text:
        if ch == 'Е':
            out.append(ord('E'))
        elif 'А' <= ch <= 'я' or ch in 'Ёё':
            out.append(ch.encode('cp1251')[0])
        else:
            out.append(ord(ch))
    return out


def main(path, out, fonts, texts):
    p = ue3pkg.Package(path)
    d = p.d
    rows = []
    for i, e in enumerate(p.exports):
        name = p.path(i + 1).split('.')[-1]
        if p.cls(e) != 'Font' or name not in fonts:
            continue
        props, end = ue3font.props(p, d, e['off'] + 4)
        n = end + 4
        chars = [struct.unpack_from('>iiii', d, n + k * 17) + (d[n + k * 17 + 16],) for k in range(256)]
        tex = next(pp for pp in props if pp[0] == 'Textures')
        cnt = struct.unpack_from('>I', d, tex[4])[0]
        pages = []
        for j in range(cnt):
            ti = struct.unpack_from('>i', d, tex[4] + 4 + 4 * j)[0]
            te = p.exports[ti - 1]
            dd = p.data(te)
            w, h = struct.unpack_from('>II', dd, len(dd) - 8)
            # The mip: after the properties, 16 bytes, the mip count, the bulk header.
            pl, pe = ue3font.props(p, d, te['off'] + 4)
            to = pe + 20
            size, off = struct.unpack_from('>II', d, to + 8)
            tiled = d[off:off + size]
            bw, bh = w // 4, h // 4
            lin = bytearray(bw * bh * 16)
            sw = xtex.swap16(tiled)
            for y in range(bh):
                for x in range(bw):
                    k = xtex.tiled_index(x, y, bw, 16)
                    lin[(y * bw + x) * 16:(y * bw + x + 1) * 16] = sw[k * 16:k * 16 + 16]
            pages.append(xtex.dxt5_decode(bytes(lin), w, h))
        for t in texts:
            cs = codes(t)
            H = max(chars[c][3] for c in cs)
            W = sum(chars[c][2] for c in cs)
            img = np.zeros((H, W + 2, 4), np.uint8)
            x = 0
            for c in cs:
                u, v, cw, ch, pg = chars[c]
                if cw > 0 and pg < len(pages):
                    img[:ch, x:x + cw] = pages[pg][v:v + ch, u:u + cw]
                x += cw
            a = img[..., 3:4].astype(np.float32) / 255
            rgb = img[..., :3] * a + 70 * (1 - a)
            rows.append(rgb.astype(np.uint8))
            print(name, t, 'width', W)
    w = max(r.shape[1] for r in rows)
    sheet = np.vstack([np.pad(r, ((0, 4), (0, w - r.shape[1]), (0, 0)), constant_values=30) for r in rows])
    Image.fromarray(sheet).resize((sheet.shape[1] * 2, sheet.shape[0] * 2), Image.NEAREST).save(out)


if __name__ == '__main__':
    a = sys.argv[1:]
    k = a.index('--')
    main(a[0], a[1], a[2:k], a[k + 1:])
