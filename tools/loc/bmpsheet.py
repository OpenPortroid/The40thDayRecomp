"""32-bit top-down BMPs (straight alpha, as the font dumps write them) over grey, stacked into one PNG.

usage: py tools/loc/bmpsheet.py <out.png> <bmp>...
"""
import struct, sys
import numpy as np
from PIL import Image


def load(path):
    d = open(path, 'rb').read()
    off, w, h = struct.unpack_from('<I', d, 10)[0], struct.unpack_from('<i', d, 18)[0], struct.unpack_from('<i', d, 22)[0]
    a = np.frombuffer(d, np.uint8, w * abs(h) * 4, off).reshape(abs(h), w, 4)
    rgb = a[..., [2, 1, 0]].astype(np.float32); al = a[..., 3:4].astype(np.float32) / 255
    out = rgb * al + 96 * (1 - al)
    return out.astype(np.uint8) if h < 0 else out[::-1].astype(np.uint8)


imgs = [load(p) for p in sys.argv[2:]]
w = max(i.shape[1] for i in imgs)
sheet = np.vstack([np.pad(i, ((0, 6), (0, w - i.shape[1]), (0, 0)), constant_values=40) for i in imgs])
Image.fromarray(sheet).save(sys.argv[1])
print(sheet.shape)
