"""Printable strings of tools\\image.bin that match a regular expression
(case-insensitive).

  python imggrep.py "desync|lockstep" [max]
"""
import os
import re
import sys

IMAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "image.bin")
BASE = 0x82000000


def main():
    img = open(IMAGE, "rb").read()
    pattern = re.compile(sys.argv[1].encode("latin-1"), re.I)
    limit = int(sys.argv[2]) if len(sys.argv) > 2 else 200
    shown = 0
    for m in re.finditer(rb"[\x20-\x7e]{4,}", img):
        if pattern.search(m.group()):
            print("%08X %s" % (BASE + m.start(), m.group()[:160].decode("latin-1")))
            shown += 1
            if shown >= limit:
                print("...")
                break


main()
