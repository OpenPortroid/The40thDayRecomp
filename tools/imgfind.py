"""Finds text in tools\\image.bin (ASCII and big-endian UTF-16), then the
places that hold a pointer to each hit and the code that builds its address
(lis/addi pairs are searched in the generated sources by the address).

  python imgfind.py CANCELMATINEE [more ...]
"""
import os
import struct
import sys

IMAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "image.bin")
BASE = 0x82000000


def main():
    img = open(IMAGE, "rb").read()
    for text in sys.argv[1:]:
        for name, needle in (("ascii", text.encode("latin-1")), ("utf16", text.encode("utf-16-be"))):
            at = 0
            while True:
                at = img.find(needle, at)
                if at < 0:
                    break
                addr = BASE + at
                refs = []
                packed = struct.pack(">I", addr)
                r = 0
                while len(refs) < 8:
                    r = img.find(packed, r)
                    if r < 0:
                        break
                    if r % 4 == 0:
                        refs.append("%08X" % (BASE + r))
                    r += 1
                ctx = img[at:at + 48]
                shown = ctx.decode("utf-16-be", "replace") if name == "utf16" else ctx.decode("latin-1")
                print("%08X %s %r refs=%s" % (addr, name, shown.split("\0")[0], ",".join(refs)))
                at += 1


main()
