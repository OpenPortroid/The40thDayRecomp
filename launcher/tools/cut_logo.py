# Cuts the black background out of a logo picture and writes launcher\res\logo.png.
# Usage: python cut_logo.py <logo> [<out.png>]
#
# Background = the dark areas: those that touch the picture's edge and the enclosed
# ones (letter counters, the hole of the O). A dark area mostly surrounded by red
# stays: the black lettering on the red "40th Day" sticker. The edges get a soft
# alpha from the brightness, with the black matte divided out of the colour.
import os
import sys

import numpy as np
from PIL import Image
from scipy import ndimage

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = sys.argv[1]
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "res", "logo.png")
LO, HI = 14, 46  # brightness (max of R, G, B): below LO background, above HI opaque

rgb = np.asarray(Image.open(SRC).convert("RGB")).astype(np.float32)
r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
bright = rgb.max(axis=2)
red = (r > 120) & (r > g * 1.8) & (r > b * 1.8)

dark = bright < HI
# The red sticker as a solid shape: its black print is inside it.
sticker = ndimage.binary_closing(red, np.ones((25, 25), bool), iterations=2)
sticker = ndimage.binary_fill_holes(sticker)
labels, n = ndimage.label(dark)
background = np.zeros(dark.shape, bool)
ring = np.ones((3, 3), bool)
for i, sl in enumerate(ndimage.find_objects(labels), start=1):
    # The area with a 2 px margin, to look at its neighbours.
    y0, y1 = max(sl[0].start - 2, 0), sl[0].stop + 2
    x0, x1 = max(sl[1].start - 2, 0), sl[1].stop + 2
    comp = labels[y0:y1, x0:x1] == i
    border = ndimage.binary_dilation(comp, ring, iterations=2) & ~comp
    nb = border.sum()
    if nb and red[y0:y1, x0:x1][border].sum() / nb > 0.4:
        continue  # black print on the red sticker
    if sticker[y0:y1, x0:x1][comp].mean() > 0.6:
        continue  # the same, where it touches the letters next to the sticker
    background[y0:y1, x0:x1] |= comp

alpha = np.ones(dark.shape, np.float32)
soft = np.clip((bright - LO) / (HI - LO), 0, 1)
alpha[background] = soft[background]
# Divide the black matte out where the alpha is partial (the colour was mixed with black).
a = np.maximum(alpha, 1e-3)[..., None]
col = np.where(alpha[..., None] < 1, np.clip(rgb / a, 0, 255), rgb)
out = np.dstack([col, alpha * 255]).astype(np.uint8)
img = Image.fromarray(out, "RGBA")

bbox = img.getchannel("A").point(lambda v: 255 if v > 8 else 0).getbbox()
PAD = 6
img = img.crop((max(bbox[0] - PAD, 0), max(bbox[1] - PAD, 0), min(bbox[2] + PAD, img.size[0]), min(bbox[3] + PAD, img.size[1])))
w = 900
img = img.resize((w, round(img.size[1] * w / img.size[0])), Image.LANCZOS)
img.save(OUT)
print("logo", img.size, "->", OUT)
