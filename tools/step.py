"""Sends scripted pad input to the running game and saves what it shows after.

  python step.py NAME [--wait SEC] [--dir work\\run] [steps...]

Writes the steps to input.script (see port\\src\\input_script.cpp), waits,
captures a frame (capture.trigger) and copies the presented picture to
<dir>\\shots\\NAME.png. No steps = just the picture.
"""
import glob
import os
import shutil
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)


def main():
    args = sys.argv[1:]
    name = args.pop(0)
    wait = 3.0
    run_dir = os.path.join(ROOT, "work", "run")
    while args and args[0] in ("--wait", "--dir"):
        if args[0] == "--wait":
            wait = float(args[1])
        else:
            run_dir = os.path.abspath(args[1])
        args = args[2:]
    if args:
        with open(os.path.join(run_dir, "input.script"), "w") as f:
            f.write(" ".join(args))
        time.sleep(wait)
    cap = os.path.join(run_dir, "capture")
    shutil.rmtree(cap, ignore_errors=True)
    open(os.path.join(run_dir, "capture.trigger"), "w").close()
    index = os.path.join(cap, "index.txt")
    for _ in range(100):
        time.sleep(0.2)
        if os.path.exists(index) and not os.path.exists(os.path.join(run_dir, "capture.trigger")):
            break
    time.sleep(1.0)
    subprocess.run([sys.executable, os.path.join(TOOLS, "capture_to_png.py"), cap], stdout=subprocess.DEVNULL)
    shots = sorted(glob.glob(os.path.join(cap, "*_presented.png")))
    if not shots:
        # No window (started from a service session): the last render target.
        shots = sorted(glob.glob(os.path.join(cap, "*_color.png")))
    if not shots:
        print("no picture captured")
        return
    out = os.path.join(run_dir, "shots")
    os.makedirs(out, exist_ok=True)
    dst = os.path.join(out, name + ".png")
    shutil.copyfile(shots[-1], dst)
    print(dst)


main()
