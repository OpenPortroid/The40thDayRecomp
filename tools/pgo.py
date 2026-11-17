"""Training runs of the instrumented build for profile-guided optimization.

  python pgo.py [--secs 40] [CHECKPOINT...]

Needs "build.cmd pgo-gen" first (port\\out\\build\\pgo-gen). Each checkpoint
(by default one level of every chapter) is loaded in a test window
(mission.py, folder work\\pgo, god mode, frame rate unlocked), played for
--secs seconds where the player stands (enemies come and fight) - 01_00 also
walks the jbgear route - and the profile is written (pgo.dump, see
port\\src\\pgo.cpp) to pgo\\ao40-<pid>.profraw. Then "build.cmd pgo-merge"
and "build.cmd". Only the games this script started are stopped.
"""
import os
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import route  # noqa: E402

EXE = os.path.join(ROOT, "port", "out", "build", "pgo-gen", "ao40recomp.exe")
CHECKPOINTS = ["01_00", "02_01", "03_01", "04_01", "05_01", "06_01", "07_01"]
ROUTES = {"01_00": "jbgear"}


def alive(pid):
    out = subprocess.run(["tasklist", "/fi", "pid eq %d" % pid, "/fo", "csv", "/nh"], capture_output=True,
                         text=True, errors="replace").stdout
    return "ao40recomp" in out


def train(checkpoint, run_dir, secs, env):
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), checkpoint, "--god", "--dir", run_dir,
                            "--exe", EXE, "--ao2_fps_unlock=true", "--ao2_fps_target=240", "--ao2_present_interval=0"],
                           env=env)
    pid = int(open(os.path.join(run_dir, "game.pid")).read())
    try:
        if code != 0:
            print("%s: the level did not become playable, the profile so far is kept" % checkpoint)
        else:
            console = os.path.join(run_dir, "console.txt")
            for x, y, z in route.ROUTES.get(ROUTES.get(checkpoint), []):
                with open(console, "w") as f:
                    f.write("teleport %g %g %g\n" % (x, y, z))
                time.sleep(5)
            time.sleep(secs)
        if alive(pid):
            dump = os.path.join(run_dir, "pgo.dump")
            open(dump, "w").close()
            deadline = time.time() + 120
            while os.path.exists(dump) and time.time() < deadline:
                time.sleep(0.5)
            print("%s: profile %s" % (checkpoint, "written" if not os.path.exists(dump) else "NOT written"))
    finally:
        subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), "stop", "--dir", run_dir])
        while alive(pid):
            time.sleep(0.5)


def main():
    args = sys.argv[1:]
    secs = 40.0
    if "--secs" in args:
        i = args.index("--secs")
        secs = float(args[i + 1])
        del args[i:i + 2]
    if not os.path.isfile(EXE):
        sys.exit("no %s: build.cmd pgo-gen first" % EXE)
    run_dir = os.path.join(ROOT, "work", "pgo")
    os.makedirs(os.path.join(ROOT, "pgo"), exist_ok=True)
    env = dict(os.environ)
    env["LLVM_PROFILE_FILE"] = os.path.join(ROOT, "pgo", "ao40-%p.profraw")
    for checkpoint in args or CHECKPOINTS:
        train(checkpoint, run_dir, secs, env)


main()
