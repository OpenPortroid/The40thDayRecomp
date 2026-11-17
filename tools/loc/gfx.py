"""Scaleform GFX movies (GFxMovieInfo exports): tags.

usage: py tools/loc/gfx.py <pkg.xxx> [export name substring]   -> tags of each GFx movie
"""
import struct, sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
import ue3pkg

TAGS = {0: 'End', 1: 'ShowFrame', 2: 'DefineShape', 9: 'SetBackgroundColor', 11: 'DefineText', 12: 'DoAction',
        26: 'PlaceObject2', 28: 'RemoveObject2', 32: 'DefineShape3', 33: 'DefineText2', 37: 'DefineEditText',
        39: 'DefineSprite', 43: 'FrameLabel', 48: 'DefineFont2', 56: 'ExportAssets', 57: 'ImportAssets',
        59: 'DoInitAction', 62: 'DefineFontInfo2', 69: 'FileAttributes', 70: 'PlaceObject3', 71: 'ImportAssets2',
        73: 'DefineFontAlignZones', 74: 'CSMTextSettings', 75: 'DefineFont3', 77: 'Metadata', 83: 'DefineShape4',
        86: 'DefineSceneAndFrameLabelData', 88: 'DefineFontName', 1000: 'ExporterInfo', 1001: 'DefineExternalImage',
        1002: 'FontTextureInfo', 1003: 'DefineExternalGradient', 1004: 'DefineGradientMap',
        1005: 'DefineCompactedFont', 1006: 'DefineExternalSound', 1007: 'DefineExternalStreamSound',
        1008: 'DefineSubImage', 1009: 'DefineExternalImage2'}


def movie_bytes(pkg, e):
    """The GFX file inside a GFxMovieInfo export (after its properties: a byte array)."""
    d = pkg.data(e)
    i = d.find(b'GFX')
    if i < 0:
        i = d.find(b'CFX')
    return d, i


def rect_len(d, o):
    nbits = d[o] >> 3
    return (5 + 4 * nbits + 7) // 8


def tags(m):
    """(code, body offset, body length) of the movie's top-level tags."""
    o = 8
    o += rect_len(m, o) + 4
    out = []
    while o + 2 <= len(m):
        h = struct.unpack_from('<H', m, o)[0]; o += 2
        code, ln = h >> 6, h & 0x3f
        if ln == 0x3f:
            ln = struct.unpack_from('<I', m, o)[0]; o += 4
        out.append((code, o, ln))
        o += ln
        if code == 0:
            break
    return out


if __name__ == '__main__':
    p = ue3pkg.Package(sys.argv[1])
    flt = sys.argv[2] if len(sys.argv) > 2 else ''
    for i, e in enumerate(p.exports):
        if p.cls(e) != 'GFxMovieInfo' or flt not in e['name']:
            continue
        d, at = movie_bytes(p, e)
        m = d[at:]
        print('==', e['name'], 'gfx at', at, 'len', struct.unpack_from('<I', m, 4)[0], len(m))
        from collections import Counter
        c = Counter()
        for code, o, ln in tags(m):
            c[TAGS.get(code, code)] += 1
            if code in (75, 48, 1002, 88, 57, 71, 56, 1000, 1001, 1009, 1005):
                print(' ', TAGS.get(code, code), o, ln, m[o:o + 40].hex())
        print(' ', dict(c))
