"""Compare paired particle composites from a full native renderer capture."""

import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    directory = parser.parse_args().capture
    entries = {}
    for line in (directory / "index.txt").read_text().splitlines():
        name, *fields = line.split()
        if name.startswith("particles_"):
            entries[name] = tuple(map(int, fields))
    draws = {name.rsplit("_", 1)[1] for name in entries}
    if not draws:
        parser.error("no particle composites in this capture")
    for draw in sorted(draws, key=int):
        names = [f"particles_{mode}_{draw}" for mode in ("reference", "fast")]
        if not all(name in entries for name in names) or entries[names[0]] != entries[names[1]]:
            parser.error(f"missing or incompatible reference for draw {draw}")
        w, h, stride, fmt, swap = entries[names[0]]
        if fmt != 10 or swap or not (0 < w * 8 <= stride and h > 0):
            parser.error(f"expected RGBA16F at draw {draw}")
        a, b = [directory / f"{name}.raw" for name in names]
        with a.open("rb") as original, b.open("rb") as optimized:
            for y in range(h):
                left, right = original.read(stride)[:w * 8], optimized.read(stride)[:w * 8]
                if min(len(left), len(right)) < w * 8:
                    parser.error(f"truncated capture at row {y}")
                if left != right:
                    x = next(i for i in range(w * 8) if left[i] != right[i]) // 8
                    raise SystemExit(f"draw {draw}: first difference at ({x}, {y})")
        print(f"draw {draw}: identical {w}x{h} RGBA16F targets")


if __name__ == "__main__":
    main()
