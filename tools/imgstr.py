"""C strings (or hex words) at guest addresses in tools\\image.bin.

  python imgstr.py 0x821388BC [0x...]      strings
  python imgstr.py -x 0x8371B178 [count]   big-endian words
"""
import os
import struct
import sys

IMAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "image.bin")
BASE = 0x82000000


def main():
    img = open(IMAGE, "rb").read()
    args = sys.argv[1:]
    if args[0] == "-x":
        at = int(args[1], 16) - BASE
        count = int(args[2]) if len(args) > 2 else 16
        for i in range(count):
            w = struct.unpack_from(">I", img, at + i * 4)[0]
            print("%08X: %08X  %g" % (BASE + at + i * 4, w, struct.unpack(">f", struct.pack(">I", w))[0]))
        return
    for a in args:
        at = int(a, 16) - BASE
        end = img.find(b"\0", at)
        print("%s: %r" % (a, img[at:min(end, at + 200)].decode("latin-1")))


main()
