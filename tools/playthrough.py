"""Checkpoints in a row with the autopilot, every crash and failure written down.

  python tools/playthrough.py [--fresh] [--tries N] 01_00 01_01 ...    those checkpoints
  python tools/playthrough.py [--fresh] [--tries N] --chapter 1        all that have routes, in the game's order

A game crash (autopilot.py's exit 2) is noted in CRASHES.md and the checkpoint
tried again, up to N times (8); any other failure is noted there too and ends
the run, exit 1. The player and the partner are in god mode.
"""
import datetime
import os
import re
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
RUN = os.path.join(ROOT, "work", "run")
CRASHES = os.path.join(ROOT, "CRASHES.md")
ROUTES = os.path.join(TOOLS, "routes")
HEADER = """# Crashes and failures of the automated playthrough

Written by `tools/playthrough.py`. A crash report's text and dump are in `work/run` under the name given.

| When | Checkpoint | What | Details |
|---|---|---|---|
"""
# Seconds without progress: the player is locked for a while after a scene here.
STUCK = {"01_021": 60, "01_031": 60, "02_021": 60, "02_031": 120, "02_04": 120, "02_05": 90, "02_051": 90}


def note(checkpoint, what, details):
    if not os.path.isfile(CRASHES):
        with open(CRASHES, "w", encoding="utf-8") as f:
            f.write(HEADER)
    with open(CRASHES, "a", encoding="utf-8") as f:
        f.write("| %s | %s | %s | %s |\n" % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), checkpoint, what,
                                             details.replace("|", "/")))


def crash_details():
    reports = sorted(f for f in os.listdir(RUN) if f.startswith("crash_") and f.endswith(".txt"))
    if not reports:
        return "no crash report"
    with open(os.path.join(RUN, reports[-1]), errors="replace") as f:
        f.readline()
        exception = f.readline().strip()
        guest = f.readline().strip()
    return "%s, `%s`, `%s`" % (reports[-1], exception, guest)


def route_order(chapter):
    names = [f[:-5] for f in os.listdir(ROUTES) if re.fullmatch(r"%02d_\d+\.path" % chapter, f)]
    # 01_00, 01_01, 01_011, 01_012, 01_02: as text, the game's order.
    return sorted(names)


def run(checkpoint, fresh):
    args = [sys.executable, os.path.join(TOOLS, "autopilot.py"), "run", checkpoint, "--god", "--timeout", "600"]
    if checkpoint in STUCK:
        args += ["--stuck", str(STUCK[checkpoint])]
    if fresh:
        args.append("--fresh")
    process = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=ROOT, encoding="utf-8",
                               errors="replace")
    lines = []
    for line in process.stdout:
        lines.append(line.rstrip())
    return process.wait(), lines


def main():
    args = sys.argv[1:]
    fresh = "--fresh" in args
    if fresh:
        args.remove("--fresh")
    tries = 8
    if "--tries" in args:
        i = args.index("--tries")
        tries = int(args[i + 1])
        del args[i:i + 2]
    if "--chapter" in args:
        i = args.index("--chapter")
        args = route_order(int(args[i + 1]))
    if not args:
        sys.exit(__doc__)
    total = time.time()
    for checkpoint in args:
        for attempt in range(1, tries + 1):
            start = time.time()
            code, lines = run(checkpoint, fresh)
            fresh = False
            print("%s: exit %d in %.0f s (try %d)" % (checkpoint, code, time.time() - start, attempt), flush=True)
            if code == 0:
                break
            if code == 2:
                details = crash_details()
                print("  crash: " + details, flush=True)
                note(checkpoint, "crash", details)
                continue
            why = [l for l in lines if re.match(r"(no progress|picture|no travel|no route)", l)]
            print("\n".join("  " + l for l in lines[-15:]), flush=True)
            note(checkpoint, "does not pass (exit %d)" % code, "; ".join(why) or (lines[-1] if lines else "no output"))
            print("STOPPED at %s" % checkpoint, flush=True)
            return 1
        else:
            print("STOPPED at %s: crashed every time" % checkpoint, flush=True)
            return 1
    print("PASSED %d checkpoints in %.0f s" % (len(args), time.time() - total), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
