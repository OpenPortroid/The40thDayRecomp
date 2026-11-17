# XDVDFS reader: list files of an Xbox 360 disc image, extract chosen ones.
#   xiso.py <iso> list
#   xiso.py <iso> extract <dest> <path> [<path>...]   (paths as printed by list)
import os
import struct
import sys

SECTOR = 2048
OFFSETS = [0x00000000, 0x0000FB20, 0x00020600, 0x02080000, 0x0FD90000]


def find_base(f):
    for off in OFFSETS:
        f.seek(off + 32 * SECTOR)
        if f.read(20) == b"MICROSOFT*XBOX*MEDIA":
            return off
    raise SystemExit("not an XDVDFS image")


def walk(f, base, sector, size, prefix, out):
    f.seek(base + sector * SECTOR)
    table = f.read(size)

    def node(pos):
        if pos >= len(table):
            return
        left, right, sec, length, attr, nlen = struct.unpack_from("<HHIIBB", table, pos)
        if left == 0xFFFF:
            return
        name = table[pos + 14:pos + 14 + nlen].decode("latin-1")
        if left:
            node(left * 4)
        path = prefix + name
        if attr & 0x10:
            if length:
                walk(f, base, sec, length, path + "/", out)
        else:
            out.append((path, sec, length))
        if right:
            node(right * 4)

    node(0)


def main():
    iso = sys.argv[1]
    with open(iso, "rb") as f:
        base = find_base(f)
        f.seek(base + 32 * SECTOR + 20)
        root_sector, root_size = struct.unpack("<II", f.read(8))
        files = []
        walk(f, base, root_sector, root_size, "", files)
        if sys.argv[2] == "list":
            total = 0
            for path, sec, length in sorted(files):
                print(f"{length:>12} {path}")
                total += length
            print(f"{total:>12} total, {len(files)} files, base 0x{base:X}")
            return
        dest = sys.argv[3]
        # extractall <dest> [skipped top-level names...]: everything else,
        # files already present with the right size are kept.
        everything = sys.argv[2] == "extractall"
        want = {p.lower() for p in sys.argv[4:]}
        for path, sec, length in files:
            if everything:
                if path.split("/")[0].lower() in want:
                    continue
            elif path.lower() not in want:
                continue
            out = os.path.join(dest, path.replace("/", os.sep))
            if everything and os.path.isfile(out) and os.path.getsize(out) == length:
                continue
            os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
            f.seek(base + sec * SECTOR)
            left = length
            with open(out, "wb") as o:
                while left:
                    chunk = f.read(min(left, 4 << 20))
                    if not chunk:
                        raise SystemExit("short read: " + path)
                    o.write(chunk)
                    left -= len(chunk)
            if not everything:
                print("extracted", path, length)
        print("done")


main()
