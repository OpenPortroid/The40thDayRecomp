"""Loads a campaign checkpoint in the running game and waits for gameplay.

  python cp.py NAME [--dir work\\run] [--shot]

Seconds instead of a restart: writes "checkpoint NAME" to console.txt (see
port\\src\\console_cmd.cpp), waits until the old level is gone and the new one
is playable (waitgame.py), prints the time. --shot saves a picture to
<dir>\\shots\\cp_NAME.png. Start the game once with
  python run.py --ao2_start_checkpoint=NAME --ao2_auto_skip_cutscenes=true
"""
import os
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)


def main():
    args = [a for a in sys.argv[1:] if a != "--shot"]
    name = args.pop(0)
    run_dir = os.path.join(ROOT, "work", "run")
    if args[:1] == ["--dir"]:
        run_dir = os.path.abspath(args[1])
    out = subprocess.check_output(["tasklist", "/fi", "imagename eq ao40recomp.exe", "/fo", "csv", "/nh"]).decode(errors="replace")
    pids = [int(line.split(",")[1].strip('"')) for line in out.splitlines() if line.startswith('"ao40recomp')]
    if not pids:
        sys.exit("the game is not running")
    with open(os.path.join(run_dir, "console.txt"), "w") as f:
        f.write("checkpoint %s\n" % name)
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "waitgame.py"), str(pids[0]), "180", "--gone"])
    if "--shot" in sys.argv:
        subprocess.call([sys.executable, os.path.join(TOOLS, "step.py"), "cp_" + name, "--dir", run_dir, "--wait", "1"])
    sys.exit(code)


main()
