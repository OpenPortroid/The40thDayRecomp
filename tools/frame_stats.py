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
    print(f">50 ms: {sum(t > 50 for t in times)}, p99 {p99:.2f} ms, max {times[-1]:.2f} ms")
    worst = max(frames, key=lambda row: row[1])
    print(f"worst frame {worst[0]}: command idle {worst[2]:.2f} ms, present wait {worst[3]:.2f} ms, "
          f"fence {worst[4]:.2f} ms, shaders+PSO+uploads {worst[5]:.2f} ms")


if __name__ == "__main__":
    main()
