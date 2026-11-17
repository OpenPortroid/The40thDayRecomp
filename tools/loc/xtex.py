"""Xbox 360 textures of cooked Texture2D exports: untile, DXT5 decode / encode, retile.

usage: py tools/loc/xtex.py <pkg.xxx> <texture export name> <out.png>
"""
import struct, sys, os
import numpy as np
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg


def tiled_index(x, y, w, bpp):
    """XGAddress2DTiledOffset: element index of (x, y) in a tiled surface w elements wide."""
    aw = (w + 31) & ~31
    lb = (bpp >> 2) + ((bpp >> 1) >> (bpp >> 2))
    macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (lb + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << lb
    off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4)
    return (((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
            (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb


def untile_blocks(data, bw, bh, bpp=16):
    """Tiled block data -> linear blocks (rows of bw blocks)."""
    out = bytearray(bw * bh * bpp)
    for y in range(bh):
        for x in range(bw):
            i = tiled_index(x, y, bw, bpp)
            out[(y * bw + x) * bpp:(y * bw + x + 1) * bpp] = data[i * bpp:(i + 1) * bpp]
    return bytes(out)


def tile_blocks(lin, bw, bh, bpp=16, size=None):
    out = bytearray(size or len(lin))
    for y in range(bh):
        for x in range(bw):
            i = tiled_index(x, y, bw, bpp)
            out[i * bpp:(i + 1) * bpp] = lin[(y * bw + x) * bpp:(y * bw + x + 1) * bpp]
    return bytes(out)


def swap16(b):
    a = np.frombuffer(b, dtype='>u2').astype('<u2')
    return a.tobytes()


def rgb565(c):
    r = (c >> 11) & 31; g = (c >> 5) & 63; b = c & 31
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.int32)


def dxt5_decode(lin, w, h):
    """Little-endian DXT5 blocks (rows) -> RGBA uint8 array."""
    bw, bh = w // 4, h // 4
    blk = np.frombuffer(lin, dtype=np.uint8).reshape(bh, bw, 16)
    a0 = blk[..., 0].astype(np.int32); a1 = blk[..., 1].astype(np.int32)
    abits = np.zeros((bh, bw), dtype=np.uint64)
    for i in range(6):
        abits |= blk[..., 2 + i].astype(np.uint64) << np.uint64(8 * i)
    alut = np.zeros((bh, bw, 8), dtype=np.int32)
    alut[..., 0] = a0; alut[..., 1] = a1
    gt = a0 > a1
    for i in range(1, 7):
        alut[..., i + 1] = np.where(gt, ((7 - i) * a0 + i * a1) // 7, 0)
    for i in range(1, 5):
        alut[..., i + 1] = np.where(gt, alut[..., i + 1], ((5 - i) * a0 + i * a1) // 5)
    alut[..., 6] = np.where(gt, alut[..., 6], 0)
    alut[..., 7] = np.where(gt, alut[..., 7], 255)
    c0 = blk[..., 8].astype(np.int32) | (blk[..., 9].astype(np.int32) << 8)
    c1 = blk[..., 10].astype(np.int32) | (blk[..., 11].astype(np.int32) << 8)
    cbits = (blk[..., 12].astype(np.int64) | (blk[..., 13].astype(np.int64) << 8) |
             (blk[..., 14].astype(np.int64) << 16) | (blk[..., 15].astype(np.int64) << 24))
    p0, p1 = rgb565(c0), rgb565(c1)
    clut = np.stack([p0, p1, (2 * p0 + p1) // 3, (p0 + 2 * p1) // 3], 2)
    out = np.zeros((h, w, 4), dtype=np.uint8)
    for py in range(4):
        for px in range(4):
            k = py * 4 + px
            ai = ((abits >> np.uint64(3 * k)) & np.uint64(7)).astype(np.int64)
            ci = (cbits >> (2 * k)) & 3
            a = np.take_along_axis(alut, ai[..., None], 2)[..., 0]
            c = np.take_along_axis(clut, ci[..., None, None].repeat(3, 3), 2)[:, :, 0, :]
            out[py::4, px::4, :3] = c
            out[py::4, px::4, 3] = a
    return out


def dxt5_encode_alpha(alpha, rgb=(255, 255, 255)):
    """DXT5 blocks (little-endian rows) for a single-color image with the given alpha (h, w uint8).
    Alpha blocks: the 8-level ramp between the block's min and max, best index per texel."""
    h, w = alpha.shape
    bw, bh = w // 4, h // 4
    a = alpha.reshape(bh, 4, bw, 4).transpose(0, 2, 1, 3).reshape(bh, bw, 16).astype(np.int32)
    hi = a.max(-1); lo = a.min(-1)
    # a0 > a1: 8 levels from a0 (index 0) to a1 (index 1).
    a0 = hi.copy(); a1 = lo.copy()
    same = a0 == a1
    a0 = np.where(same & (a0 < 255), a0 + 1, a0)
    a1 = np.where(same & (a0 == a1), a1 - 1, a1)
    levels = np.zeros((bh, bw, 8), dtype=np.int32)
    levels[..., 0] = a0; levels[..., 1] = a1
    for i in range(1, 7):
        levels[..., i + 1] = ((7 - i) * a0 + i * a1) // 7
    d = np.abs(a[..., :, None] - levels[..., None, :])
    idx = d.argmin(-1).astype(np.uint64)
    bits = np.zeros((bh, bw), dtype=np.uint64)
    for k in range(16):
        bits |= idx[..., k] << np.uint64(3 * k)
    out = np.zeros((bh, bw, 16), dtype=np.uint8)
    out[..., 0] = a0; out[..., 1] = a1
    for i in range(6):
        out[..., 2 + i] = ((bits >> np.uint64(8 * i)) & np.uint64(255)).astype(np.uint8)
    r, g, b = rgb
    c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    out[..., 8] = c & 255; out[..., 9] = c >> 8; out[..., 10] = c & 255; out[..., 11] = c >> 8
    return out.tobytes()


def texture_info(pkg, e):
    """(width, height, mip0 data offset in the export, mip0 size) of a cooked one-mip DXT5 Texture2D."""
    d = pkg.data(e)
    w, h = struct.unpack_from('>II', d, len(d) - 8)
    size = (w // 4) * (h // 4) * 16
    # The mip's bulk data header: flags, count, size, absolute offset; data follows.
    for o in range(0, len(d) - 16):
        if struct.unpack_from('>III', d, o + 4)[:2] == (size, size) and \
                struct.unpack_from('>I', d, o + 12)[0] == e['off'] + o + 16:
            return w, h, o + 16, size
    raise ValueError('no mip')


def decode(pkg, e):
    w, h, o, size = texture_info(pkg, e)
    d = pkg.data(e)
    tiled = d[o:o + size]
    lin = untile_blocks(swap16(tiled), w // 4, h // 4)
    return dxt5_decode(lin, w, h)


if __name__ == '__main__':
    from PIL import Image
    p = ue3pkg.Package(sys.argv[1])
    e = next(x for x in p.exports if x['name'] == sys.argv[2])
    img = decode(p, e)
    Image.fromarray(img, 'RGBA').save(sys.argv[3])
    a = img[..., 3]
    print(img.shape, 'rgb uniques', len(np.unique(img[..., :3].reshape(-1, 3), axis=0)), 'alpha range', a.min(), a.max())
    Image.fromarray(a, 'L').save(sys.argv[3].replace('.png', '_a.png'))
