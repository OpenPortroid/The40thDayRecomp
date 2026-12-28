"""Summarize an inclusive range of native_frames.csv from --ao2_native_gpu_frame_log=true."""

import argparse
import csv
import math
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--first", type=int, default=0)
    parser.add_argument("--last", type=int)
    parser.add_argument("--tail-seconds", type=float)
    args = parser.parse_args()
    if args.tail_seconds is not None and not (0 < args.tail_seconds < math.inf):
        parser.error("--tail-seconds must be positive and finite")

    frames = []
    with args.csv.open(encoding="ascii") as stream:
        # A running game may have flushed only part of its last row.
        for row in csv.reader(line for line in stream if line.endswith("\n")):
            frame = int(row[0])
            if frame >= args.first and (args.last is None or frame <= args.last):
                interval, idle, present, fence, work, prepared = map(float, row[1:])
                frames.append((frame, interval, idle, present, fence, work, prepared))
    if not frames:
        parser.error("no complete frames in range")
    if args.tail_seconds is not None:
        elapsed = 0.0
        for index in range(len(frames) - 1, -1, -1):
            elapsed += frames[index][1]
            if elapsed >= args.tail_seconds * 1000:
                frames = frames[index:]
                break
        else:
            parser.error("range shorter than requested tail")

    times = sorted(row[1] for row in frames)
    p99 = times[math.ceil(0.99 * len(times)) - 1]
    print(f"frames {frames[0][0]}..{frames[-1][0]}: {len(times)} samples, "
          f"{sum(times)/1000:.3f} s, prepared {sum(r[-1] == 1 for r in frames)}")
    print(f"{1000 * len(times) / sum(times):.1f} FPS, "
          f"{100 * sum(t <= 1000 / 150 for t in times) / len(times):.1f}% within 150 FPS budget, "
          f"{100 * sum(t <= 5 for t in times) / len(times):.1f}% within 200 FPS budget")
    print(f">50 ms: {sum(t > 50 for t in times)}, p99 {p99:.2f} ms, max {times[-1]:.2f} ms")
    worst = max(frames, key=lambda row: row[1])
    print(f"worst frame {worst[0]}: command idle {worst[2]:.2f} ms, present wait {worst[3]:.2f} ms, "
          f"fence {worst[4]:.2f} ms, shaders+PSO+uploads {worst[5]:.2f} ms")

    commands = args.csv.with_name("native_commands.csv")
    if args.csv.name == "native_frames.csv" and commands.exists():
        with commands.open(encoding="ascii") as stream:
            rows = {int(row["frame"]): row for row in csv.DictReader(
                line for line in stream if line.endswith("\n"))}
        if worst[0] in rows:
            row = rows[worst[0]]
            print(f"worst frame inclusive CPU times: draw {row['draw_ms']} ms, resolve {row['resolve_ms']} ms")
        matched = [rows[f[0]] for f in frames if f[0] in rows]
        if matched:
            pending = sum(int(r["pending"]) for r in matched)
            blocked = sum(int(r["pending"]) > 0 for r in matched)
            adopted = sum(int(r["mid_frame_psos"]) for r in matched)
            print(f"{len(matched)} command samples: {pending} pending draws in {blocked} frames, "
                  f"{adopted} mid-frame PSO adoptions")


if __name__ == "__main__":
    main()
