"""Loads a campaign checkpoint in the running game and waits for gameplay.

  python cp.py NAME [--dir work\\run] [--pid PID] [--shot]

Seconds instead of a restart: writes "checkpoint NAME" to console.txt (see
port\\src\\console_cmd.cpp), waits until the old level is gone and the new one
is playable (campaign_check.py), prints the time. --shot saves a picture to
<dir>\\shots\\cp_NAME.png. Start the game once with
  python run.py --ao2_start_checkpoint=NAME --ao2_auto_skip_cutscenes=true
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys

from campaign_check import check, k32

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)


def select_pid(pids, directory, requested):
    if requested is None and (directory / "game.pid").exists():
        requested = int((directory / "game.pid").read_text().strip())
    if requested is not None:
        if requested not in pids:
            sys.exit(f"no running ao40recomp.exe with PID {requested}")
        return requested
    if len(pids) != 1:
        sys.exit("expected one running game, specify --pid for a dedicated test instance")
    return pids[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--dir", type=Path, default=Path(ROOT) / "work/run")
    parser.add_argument("--pid", type=int)
    parser.add_argument("--shot", action="store_true")
    args = parser.parse_args()
    name = args.name
    if not re.fullmatch(r"[0-9]{2}_[0-9]{2,3}", name) or re.fullmatch(r"00_0[0-5]", name):
        parser.error("invalid campaign checkpoint")
    run_dir = args.dir.resolve()
    out = subprocess.check_output(["tasklist", "/fi", "imagename eq ao40recomp.exe", "/fo", "csv", "/nh"]).decode(errors="replace")
    pids = [int(line.split(",")[1].strip('"')) for line in out.splitlines() if line.startswith('"ao40recomp')]
    pid = select_pid(pids, run_dir, args.pid)
    handle = k32.OpenProcess(0x1410, False, pid)
    if not handle:
        sys.exit("cannot open test process")
    try:
        print(check(handle, run_dir, name, False, timeout=180))
    finally:
        k32.CloseHandle(handle)
    if args.shot:
        subprocess.check_call([sys.executable, os.path.join(TOOLS, "step.py"), "cp_" + name, "--dir", run_dir, "--wait", "1"])


if __name__ == "__main__":
    main()
