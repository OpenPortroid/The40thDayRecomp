"""Frame rate benchmark: a checkpoint (and points of a route) with the frame
rate unlocked, measured from the game's own statistics.

  python bench.py [CHECKPOINT=01_00] [--label L] [--secs 20] [--settle 10] [--spots ROUTE]
                  [--runs N] [--exe PATH] [--size WxH] [game flags...]

The game starts in its own test window (mission.py, folder work\\bench, god
mode, cutscenes skipped) with no frame cap: ao2_fps_target=1000,
ao2_present_interval=0, no overlay. Once the level is playable it waits
--settle seconds (pipelines, streaming), then measures --secs seconds where
the player stands; --spots ROUTE (route.py) teleports to each point of the
route and measures there too. Per place:

  fps       average of decouple.log's seconds, the slowest second
  tick      engine tick (a simulation step) and a draw-only frame, ms
  gpu       GPU time per frame by category (native_gpu.log), ms
  gpu thr   the renderer thread's CPU time per frame by phase, ms
  threads   the busiest threads' CPU time per frame (cpuload.py), ms

--runs N repeats the whole run and prints the average too. Every result
line goes to work\\bench\\results.txt with the label, the time and the
build's date, so builds can be compared afterwards. --exe benches another
copy of the game (run.py). Only the game this script started is stopped.
"""
import datetime
import os
import re
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import route  # noqa: E402

EXE = os.path.join(ROOT, "port", "out", "build", "win-amd64-release", "ao40recomp.exe")


def take(args, name, default, conv=str):
    if name in args:
        i = args.index(name)
        value = conv(args[i + 1])
        del args[i:i + 2]
        return value
    return default


def read_from(path, offset):
    try:
        with open(path, "rb") as f:
            f.seek(offset)
            return f.read().decode("utf-8", "replace")
    except OSError:
        return ""


def size_of(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def alive(pid):
    out = subprocess.run(["tasklist", "/fi", "pid eq %d" % pid, "/fo", "csv", "/nh"], capture_output=True,
                         text=True, errors="replace").stdout
    return "ao40recomp" in out


def mean(values):
    return sum(values) / len(values) if values else 0.0


def measure(pid, run_dir, secs):
    """Statistics of the next secs seconds."""
    dec_log = os.path.join(run_dir, "decouple.log")
    gpu_log = os.path.join(run_dir, "native_gpu.log")
    dec0, gpu0 = size_of(dec_log), size_of(gpu_log)
    cpu = subprocess.run([sys.executable, os.path.join(TOOLS, "cpuload.py"), str(pid), str(secs), "6"],
                         capture_output=True, text=True, errors="replace").stdout
    # the last second's line and the last stats block
    time.sleep(1.5)
    r = {"fps": [], "tick": [], "draw": [], "gpu": {}, "phase": {}, "threads": []}
    for line in read_from(dec_log, dec0).splitlines():
        m = re.search(r"fps=([\d.]+) .*engine tick avg ([\d.]+) .*draw-only \d+, avg ([\d.]+)", line)
        if m:
            r["fps"].append(float(m.group(1)))
            r["tick"].append(float(m.group(2)))
            r["draw"].append(float(m.group(3)))
    fps = mean(r["fps"]) or 1.0
    for line in read_from(gpu_log, gpu0).splitlines():
        if "gpu ms/frame:" in line:
            body, _, total = line.split("gpu ms/frame:")[1].partition("| total")
            for name, value in re.findall(r"(\w+) ([\d.]+)", body):
                r["gpu"].setdefault(name, []).append(float(value))
            r["gpu"].setdefault("total", []).append(float(total))
        elif "draw phases ms/s:" in line:
            body, _, rest = line.split("draw phases ms/s:")[1].partition("|")
            pairs = re.findall(r"(\w+) ([\d.]+)", body)
            pairs += re.findall(r"(fence wait|present) ([\d.]+)", rest)
            for name, value in pairs:
                # ms per second -> ms per frame
                r["phase"].setdefault(name, []).append(float(value) / fps)
    for line in cpu.splitlines():
        m = re.match(r"\s*thread\s+(\d+)\s+([\d.]+)%\s*(.*)", line)
        if m:
            r["threads"].append((float(m.group(2)) * 10.0 / fps, m.group(3).strip() or m.group(1)))
    return r


def summary(name, r):
    if not r["fps"]:
        return ["%s: no decouple.log lines (did the game run?)" % name]
    lines = ["%s: fps %.1f (slowest second %.1f), tick %.2f ms, draw-only %.2f ms" %
             (name, mean(r["fps"]), min(r["fps"]), mean(r["tick"]), mean(r["draw"]))]
    if r["gpu"]:
        parts = ["%s %.2f" % (k, mean(v)) for k, v in r["gpu"].items() if k != "total" and mean(v) >= 0.01]
        lines.append("  gpu ms/frame %.2f: %s" % (mean(r["gpu"]["total"]), " ".join(parts)))
    if r["phase"]:
        work = {k: mean(v) for k, v in r["phase"].items() if k not in ("fence wait", "present")}
        parts = ["%s %.2f" % (k, v) for k, v in work.items() if v >= 0.01]
        waits = ["%s %.2f" % (k, mean(r["phase"][k])) for k in ("fence wait", "present") if k in r["phase"]]
        lines.append("  gpu thread ms/frame %.2f: %s | %s" % (sum(work.values()), " ".join(parts), " ".join(waits)))
    if r["threads"]:
        lines.append("  threads ms/frame: " + ", ".join("%s %.2f" % (n, ms) for ms, n in r["threads"][:4]))
    return lines


def wait_steady(run_dir, timeout=40):
    """Until three seconds in a row of decouple.log are within 10% of each
    other: right after the load the level is still streaming in."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        fps = [float(v) for v in re.findall(r"^fps=([\d.]+)", read_from(os.path.join(run_dir, "decouple.log"), 0),
                                            re.M)[-3:]]
        if len(fps) == 3 and min(fps) > 0.9 * max(fps):
            return
        time.sleep(1)
    print("the frame rate did not settle in %d s, measuring anyway" % timeout)


def one_run(checkpoint, run_dir, secs, settle, spots, flags):
    for name in ("decouple.log", "native_gpu.log"):
        try:
            os.remove(os.path.join(run_dir, name))
        except OSError:
            pass
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), checkpoint, "--god", "--dir", run_dir]
                           + flags)
    pid = int(open(os.path.join(run_dir, "game.pid")).read())
    results = []
    try:
        if code != 0:
            raise RuntimeError("the level did not become playable (mission.py %d)" % code)
        time.sleep(settle)
        wait_steady(run_dir)
        results.append(("start", measure(pid, run_dir, secs)))
        console = os.path.join(run_dir, "console.txt")
        for n, (x, y, z) in enumerate(route.ROUTES[spots] if spots else [], 1):
            with open(console, "w") as f:
                f.write("teleport %g %g %g\n" % (x, y, z))
            deadline = time.time() + 30
            while os.path.exists(console) and time.time() < deadline:
                time.sleep(0.2)
            time.sleep(min(settle, 5))
            results.append(("%s %d" % (spots, n), measure(pid, run_dir, secs)))
        if not alive(pid):
            raise RuntimeError("the game ended during the run")
    finally:
        subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), "stop", "--dir", run_dir])
        while alive(pid):
            time.sleep(0.5)
    return results


def merge(runs):
    """The runs' results of one place, as one."""
    out = {"fps": [], "tick": [], "draw": [], "gpu": {}, "phase": {}, "threads": []}
    for r in runs:
        for k in ("fps", "tick", "draw"):
            out[k] += r[k]
        for k in ("gpu", "phase"):
            for name, values in r[k].items():
                out[k].setdefault(name, []).extend(values)
    by_name = {}
    for r in runs:
        for ms, name in r["threads"]:
            by_name.setdefault(name, []).append(ms)
    out["threads"] = sorted(((sum(v) / len(runs), n) for n, v in by_name.items()), reverse=True)
    return out


def main():
    args = sys.argv[1:]
    label = take(args, "--label", "bench")
    secs = take(args, "--secs", 20.0, float)
    settle = take(args, "--settle", 10.0, float)
    spots = take(args, "--spots", None)
    runs = take(args, "--runs", 1, int)
    exe = take(args, "--exe", EXE, os.path.abspath)
    size = take(args, "--size", "1920x1080")
    checkpoint = args.pop(0) if args and not args[0].startswith("-") else "01_00"
    if spots and spots not in route.ROUTES:
        sys.exit("no route %s (route.py has %s)" % (spots, ", ".join(route.ROUTES)))
    width, height = size.lower().split("x")
    run_dir = os.path.join(ROOT, "work", "bench")
    flags = ["--exe", exe, "--window_width=" + width, "--window_height=" + height, "--ao2_fps_unlock=true",
             "--ao2_fps_target=1000", "--ao2_present_interval=0", "--ao2_fps_overlay=0",
             "--ao2_decouple_debug=true", "--ao2_native_gpu_stats_every=240"] + args
    built = datetime.datetime.fromtimestamp(os.path.getmtime(exe)).strftime("%Y-%m-%d %H:%M")
    all_runs = []
    for n in range(runs):
        if runs > 1:
            print("run %d of %d" % (n + 1, runs), flush=True)
        try:
            all_runs.append(one_run(checkpoint, run_dir, secs, settle, spots, flags))
        except RuntimeError as e:
            print("run %d: %s" % (n + 1, e))
    if not all_runs:
        sys.exit(1)
    head = "%s | %s | %s, exe built %s, %s %s" % (label, datetime.datetime.now().strftime("%Y-%m-%d %H:%M"),
                                                 checkpoint, built, size, " ".join(args))
    lines = [head.rstrip()]
    for i, (place, _) in enumerate(all_runs[0]):
        lines += summary(place, merge([r[i][1] for r in all_runs if i < len(r)]))
    if len(all_runs[0]) > 1:
        fps = [mean(r[i][1]["fps"]) for r in all_runs for i in range(len(r)) if r[i][1]["fps"]]
        lines.append("all places: fps %.1f" % mean(fps))
    print("\n".join(lines))
    with open(os.path.join(run_dir, "results.txt"), "a", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n\n")


main()
