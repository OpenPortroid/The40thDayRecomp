"""Starts the game straight into gameplay (~1 min) and prints the pid.

  python togame.py [CHECKPOINT=01_00] [game flags...]

Runs the game with --ao2_start_checkpoint and --ao2_auto_skip_cutscenes (the
port passes the title screen, loads the checkpoint and skips the movies by
itself), then waits until the level's intro movie is over. To go on to another
checkpoint without a restart: python cp.py NAME (seconds).
"""
import os
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))


def main():
    args = sys.argv[1:]
    if "--help" in args or "-h" in args:
        print(__doc__)
        return
    checkpoint = args.pop(0) if args and not args[0].startswith("--") else "01_00"
    directory = ["--dir", args[args.index("--dir") + 1]] if "--dir" in args else []
    subprocess.check_call([sys.executable, os.path.join(TOOLS, "run.py"), "stop"] + directory)
    time.sleep(2)
    pid = subprocess.check_output([sys.executable, os.path.join(TOOLS, "run.py"), "--ao2_start_checkpoint=" + checkpoint,
                                   "--ao2_auto_skip_cutscenes=true"] + args).decode().strip()
    # The level is there well before its intro movie may be ended (10 s of it).
    time.sleep(20)
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "waitgame.py"), pid, "180"], stdout=subprocess.DEVNULL)
    time.sleep(15)
    print(pid)
    sys.exit(code)


main()