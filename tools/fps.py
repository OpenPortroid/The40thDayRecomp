"""Frame rate of a running game from the renderer's heartbeat lines.

  python fps.py [--dir work\\run] [heartbeats=2]

Waits for heartbeat lines in native_gpu.log (one every ~10 s), times their
arrival and prints presented frames per second between them.
"""
import os
import re
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    args = sys.argv[1:]
    run_dir = os.path.join(ROOT, "work", "run")
    if args[:1] == ["--dir"]:
        run_dir = os.path.abspath(args[1])
        args = args[2:]
    count = int(args[0]) if args else 2
    log = open(os.path.join(run_dir, "native_gpu.log"), "r", errors="replace")
    log.seek(0, os.SEEK_END)
    last = None
    pending = ""
    while count >= 0:
        chunk = log.read()
        if not chunk:
            time.sleep(0.005)
            continue
        now = time.perf_counter()
        pending += chunk
        lines = pending.split("\n")
        pending = lines.pop()
        for line in lines:
            m = re.search(r"heartbeat: vblanks=\d+ swaps=(\d+)", line)
            if not m:
                continue
            swaps = int(m.group(1))
            if last:
                print("%.1f FPS (%d frames in %.2f s)" % ((swaps - last[1]) / (now - last[0]), swaps - last[1],
                                                           now - last[0]))
                sys.stdout.flush()
            last = (now, swaps)
            count -= 1


main()
