"""Text drawn with the texture fonts of a font package, as Scaleform would (no kerning).

usage: py tools/loc/fontsample.py <fonts.xxx> <out.png> [text...]

Each font of each GFxMovieInfo gets a line per text, white on black, at the
atlas's own scale. Build the Russian package outside the game with
port/out/build/win-amd64-release/cyrillic_fonts_test.exe.
"""
import os, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg, gfx, gfxfont, xtex

TEXTS = ['КАМПАНИЯ ПРОТИВОСТОЯНИЕ', 'Кампания Настройки Бонусы', 'ВЫБРАТЬ НАЗАД ЩЕЛЬ ЖЁЛТЫЙ ЙОД',
         'съешь же ещё этих мягких французских булок', 'CAMPAIGN Options 0123']


def draw(text, font, tex, atlas, scale_units):
    W, H = tex['w'], tex['h']
    pairs = dict(next(g for fid, g in tex['fonts'] if fid == font['id']))
    nom = tex['nominal']
    height = int(nom * 1.6)
    img = np.zeros((height, int(nom * 0.8 * len(text)) + 20), np.uint8)
    pen, base = 10.0, int(nom * 1.1)
    for ch in text:
        code = ord(ch)
        if code not in font['codes']:
            img[base - nom // 2:base, int(pen):int(pen) + nom // 3] = 90  # missing: a grey box
            pen += nom * 0.4
            continue
        i = font['codes'].index(code)
        adv = font['adv'][i] * scale_units
        t = pairs.get(i)
        if t is not None:
            u0, v0, u1, v1, ou, ov = tex['glyphs'][t]
            x0, y0, x1, y1 = int(round(u0 * W)), int(round(v0 * H)), int(round(u1 * W)), int(round(v1 * H))
            g = atlas[y0:y1, x0:x1]
            dx = int(round(pen + (u0 - ou) * W)); dy = int(round(base + (v0 - ov) * H))
            h, w = g.shape
            ya, xa = max(0, dy), max(0, dx)
            yb, xb = min(img.shape[0], dy + h), min(img.shape[1], dx + w)
            if yb > ya and xb > xa:
                region = img[ya:yb, xa:xb]
                np.maximum(region, g[ya - dy:yb - dy, xa - dx:xb - dx], out=region)
        pen += adv
    return img[:, :int(pen) + 10]


def main(path, out, texts):
    p = ue3pkg.Package(path)
    rows = []
    for e in p.exports:
        if p.cls(e) != 'GFxMovieInfo':
            continue
        d, at = gfx.movie_bytes(p, e)
        fonts, texs = gfxfont.fonts_of(d[at:])
        for tex in texs:
            name = tex['file'].replace('\\', '/').split('/')[-1].split('.')[0]
            te = next(x for x in p.exports if x['name'] == name or x['name'].endswith(name))
            atlas = xtex.decode(p, te)[..., 3]
            for font in fonts:
                if not any(fid == font['id'] for fid, _ in tex['fonts']):
                    continue
                # Advances: in EM units of 1024 (x20) for the nominal size.
                scale = tex['nominal'] / (1024 * 20)
                for t in texts:
                    rows.append(draw(t, font, tex, atlas, scale))
    w = max(r.shape[1] for r in rows)
    sheet = np.vstack([np.pad(r, ((0, 0), (0, w - r.shape[1]))) for r in rows])
    Image.fromarray(sheet, 'L').save(out)
    print(out, sheet.shape)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], sys.argv[3:] or TEXTS)
