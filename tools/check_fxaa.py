"""Compare the active RGBA8 scene in a native FXAA rotation capture."""

import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("rows", type=int, help="active scene height in host pixels")
    args = parser.parse_args()
    directory = args.capture
    entries = {}
    for line in (directory / "index.txt").read_text().splitlines():
        name, *fields = line.split()
        entries[name] = tuple(map(int, fields))
    for name in ("fxaa_rotated", "fxaa_reference"):
        if name not in entries or not (directory / f"{name}.raw").is_file():
            parser.error(f"{name} missing from this capture. Check FXAA source in frame_trace.txt")
    width, height, pitch, fmt, swap = entries["fxaa_rotated"]
    if entries["fxaa_reference"] != entries["fxaa_rotated"] or fmt != 28 or swap:
        parser.error("expected matching RGBA8 render targets")
    # Rotation requires full width, but the RT can extend below the scene.
    w, h = width, args.rows
    if not (0 < h <= height and 4 * width <= pitch):
        parser.error("invalid FXAA extent")
    with (directory / "fxaa_rotated.raw").open("rb") as a, (directory / "fxaa_reference.raw").open("rb") as b:
        for y in range(h):
            left, right = a.read(pitch), b.read(pitch)
            if min(len(left), len(right)) < w * 4:
                parser.error(f"truncated capture at row {y}")
            if left[:w * 4] != right[:w * 4]:
                x = next(i for i in range(w * 4) if left[i] != right[i]) // 4
                raise SystemExit(f"First FXAA mismatch at ({x}, {y})")
    print(f"{w}x{h}: {w * h} identical RGBA8 pixels")


if __name__ == "__main__":
    main()
