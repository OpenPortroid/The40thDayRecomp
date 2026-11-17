"""Walks the player through saved points one by one (console.txt teleports),
so the level's triggers on the way fire as they would on foot.

  python route.py NAME [--dir work\\run] [--wait S]

NAME: a route below. Each point waits for the game to take the command
(console.txt deleted), then S seconds (default 3) before the next one.
"""
import os
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)

ROUTES = {
    # 01_00 from the start to the meeting cutscene (SE_02_JB_gear).
    "jbgear": [
        (1699, 9397, -75),    # dark alley with lanterns
        (2755, 9231, -100),   # street by the Chi Fooy stall
        (2897, 9996, -125),   # alley behind Chi Fooy
        (3099, 9978, -125),   # alley under the red sign
        (3236, 10665, -125),  # by the gate, next to the cutscene
    ],
}


def main():
    args = sys.argv[1:]
    run_dir = os.path.join(ROOT, "work", "run")
    wait = 3.0
    if "--dir" in args:
        i = args.index("--dir")
        run_dir = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    if "--wait" in args:
        i = args.index("--wait")
        wait = float(args[i + 1])
        del args[i:i + 2]
    if len(args) != 1 or args[0] not in ROUTES:
        sys.exit(__doc__ + "\nroutes: " + ", ".join(ROUTES))
    console = os.path.join(run_dir, "console.txt")
    for n, (x, y, z) in enumerate(ROUTES[args[0]], 1):
        with open(console, "w") as f:
            f.write("teleport %g %g %g\n" % (x, y, z))
        deadline = time.time() + 30
        while os.path.exists(console) and time.time() < deadline:
            time.sleep(0.2)
        if os.path.exists(console):
            sys.exit("the game did not take point %d" % n)
        print("point %d: %g %g %g" % (n, x, y, z), flush=True)
        time.sleep(wait)


if __name__ == "__main__":
    main()
