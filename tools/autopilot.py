"""The debug autopilot (port\\src\\autopilot.cpp): the player runs a route, follows
the partner, or a route is recorded from a game someone plays.

  python autopilot.py run CHECKPOINT [--route NAME] [--god] [--fresh] [--timeout S]
      Loads the checkpoint in the game running in --dir, or with mission.py if
      none runs (or --fresh, or game flags: a new process; a rebuilt exe needs
      it, and --god only takes effect in a new process), then `go` with the
      route of that checkpoint (routes\\CHECKPOINT.path unless --route). Exit 0
      when the player got to the route's end, 1 when stuck / timed out (a
      picture of where is saved), 2 when the game crashed.
  python autopilot.py go NAME|FILE [--dir work\\run] [--timeout S]
      the running game runs the route and this waits for the end
  python autopilot.py clear [R] [--dir ...] [--timeout S]
      the running game kills the enemies within R (default 3000) of the player,
      going after those out of sight. Exit 0 when none is left.
  python autopilot.py follow [--dir ...]   run after the partner (online co-op)
  python autopilot.py stop [--dir ...]     the autopilot lets go of the pad
  python autopilot.py record CHECKPOINT [--dir ...]
      a person plays: mission.py CHECKPOINT with ao2_autopilot_record (the game
      writes the way and the A / Y presses; after a death it goes back to the
      respawn place, so only the way that worked stays). Closing the game
      window ends it -> routes\\CHECKPOINT.path
  python autopilot.py save NAME [--dir ...]   the recording so far -> routes\\NAME.path
  python autopilot.py trace NAME POINTS [--dir ...]
      a walkable route without anyone playing: the player is teleported from
      point to point of the route POINTS (they may cut through walls) and the
      AI partner (AO2Partner) walks after him on the game's own navigation;
      the partner's way -> routes\\NAME.path
  python autopilot.py where [--dir ...]    the player's place, as a route line

A route: tools\\routes\\NAME.path, one "x y z" per line, "x y z a|y [R]" a
press there (within R units), "x y z shoot TX TY TZ [N]" N aimed shots at a
place, "x y z boost TX TY TZ" the partner lifts the player over a wall towards a
place ("Подсадка"), "x y z use ACTOR REQUEST" A until the level took that context action
(ue3probe: AO2SeqEvent_CSAUsed's Originator and request; "A|B|C": B or C gone off does instead of A), "x y z exact" right to that point, "x y z clear R" stay
until no enemy is within R, '#' comments; "# jump" where the level moved the player on (a
cutscene): the autopilot waits there until it did.

`go` gives up when the player has not got 300 units nearer the end for
--stuck seconds (default 30) or after --timeout (default 900); it then saves
the picture to <dir>\\shots\\autopilot_stuck.png and prints the last lines of
autopilot.log.
"""
import ctypes
import os
import re
import struct
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
CUTSCENE_LIMIT = 120  # seconds without getting anywhere that a playing cutscene excuses
ROOT = os.path.dirname(TOOLS)
ROUTES = os.path.join(TOOLS, "routes")
sys.path.insert(0, TOOLS)


def option(args, name, default=None, cast=str):
    if name in args:
        i = args.index(name)
        value = cast(args[i + 1])
        del args[i:i + 2]
        return value
    return default


def flag(args, name):
    if name in args:
        args.remove(name)
        return True
    return False


def game_pid(run_dir):
    try:
        return int(open(os.path.join(run_dir, "game.pid")).read().strip())
    except (OSError, ValueError):
        sys.exit("no game.pid in %s (start the game with mission.py / coop.py)" % run_dir)


def player_place(mem):
    """The first local player's pawn's Location, None while it has none (as autopilot.cpp: GEngine +820 players,
    +64 controller, +528 pawn, +240 location)."""
    engine = mem.u32(0x837B7DF4)
    players = mem.u32(engine + 820) if engine else None
    player = mem.u32(players) if players else None
    controller = mem.u32(player + 64) if player else None
    pawn = mem.u32(controller + 528) if controller else None
    raw = mem.read(pawn + 240, 12) if pawn else None
    return struct.unpack(">3f", raw) if raw else None


def load_route(name):
    path = name if os.path.isfile(name) else os.path.join(ROUTES, name + ".path")
    if not os.path.isfile(path):
        sys.exit("no route %s" % path)
    pts, lines = [], []
    for line in open(path):
        if line.startswith("# jump"):
            lines.append(line)  # the level moves the player on here (autopilot.cpp: pieces)
            continue
        v = line.split("#")[0].split()
        if len(v) == 3:
            pts.append(tuple(float(c) for c in v))
        if len(v) == 2 and v[0] == "lookahead":
            lines.append(" ".join(v) + "\n")  # the route's own lookahead (tight stairs)
        if len(v) >= 3:
            lines.append(" ".join(v) + "\n")  # a point, or an action point "x y z a|y [R]", "x y z shoot X Y Z [N]"
    load_route.lines = lines
    return path, pts


def send(run_dir, text):
    tmp = os.path.join(run_dir, "autopilot.path.tmp")
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, os.path.join(run_dir, "autopilot.path"))


def log_lines(run_dir, start):
    try:
        if os.path.getsize(os.path.join(run_dir, "autopilot.log")) < start:
            start = 0  # a new game wrote it anew
        with open(os.path.join(run_dir, "autopilot.log"), "rb") as f:
            f.seek(start)
            data = f.read()
    except OSError:
        return start, []
    return start + len(data), data.decode("utf-8", "replace").splitlines()


def picture(run_dir, name):
    subprocess.call([sys.executable, os.path.join(TOOLS, "step.py"), name, "--dir", run_dir],
                    stdout=subprocess.DEVNULL)
    return os.path.join(run_dir, "shots", name + ".png")


def game_alive(run_dir):
    """Whether the process in game.pid still runs (a crash must end a run at once)."""
    with open(os.path.join(run_dir, "game.pid")) as f:
        pid = int(f.read())
    kernel32 = ctypes.windll.kernel32
    handle = kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return False
    code = ctypes.c_ulong()
    kernel32.GetExitCodeProcess(handle, ctypes.byref(code))
    kernel32.CloseHandle(handle)
    return code.value == 259  # STILL_ACTIVE


def load_in_running_game(run_dir, checkpoint):
    """The checkpoint in the game already running in run_dir, no restart. False if there is none."""
    try:
        if not game_alive(run_dir):
            return False
    except (OSError, ValueError):
        return False
    log = os.path.join(run_dir, "console_cmd.log")
    mark = "CheckpointToLoad=" + checkpoint

    def travels():
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                return f.read().count(mark)
        except OSError:
            return 0

    before = travels()
    send(run_dir, "stop\n")
    with open(os.path.join(run_dir, "console.txt"), "w") as f:
        f.write("checkpoint %s\n" % checkpoint)
    deadline = time.time() + 30
    while travels() == before:
        if time.time() > deadline or not game_alive(run_dir):
            print("no travel to %s in the running game" % checkpoint)
            return False
        time.sleep(0.25)
    print("loading %s in the running game" % checkpoint, flush=True)
    return subprocess.call([sys.executable, os.path.join(TOOLS, "waitgame.py"), str(game_pid(run_dir)), "300",
                            "--gone"]) == 0


def latest_crash(run_dir):
    crashes = sorted(f for f in os.listdir(run_dir) if f.startswith("crash_") and f.endswith(".txt"))
    if not crashes:
        return "no crash report"
    with open(os.path.join(run_dir, crashes[-1])) as f:
        f.readline()
        return "%s, %s" % (crashes[-1], f.readline().strip())


def go(run_dir, route, timeout, stuck_secs):
    path, pts = load_route(route)
    if len(pts) < 2:
        sys.exit("%s: fewer than 2 points" % path)
    end = pts[-1]
    try:
        offset = os.path.getsize(os.path.join(run_dir, "autopilot.log"))
    except OSError:
        offset = 0
    send(run_dir, "# %s\n" % os.path.basename(path) + "".join(load_route.lines))
    print("route %s: %d points, end (%.0f %.0f %.0f)" % (os.path.basename(path), len(pts), *end), flush=True)
    start = time.time()
    best, best_at, last, seg = None, start, "", -1
    moved_at = start
    shot_at, shots = 0.0, 0
    while time.time() - start < timeout:
        time.sleep(0.5)
        if not game_alive(run_dir):
            print("the game is gone: %s" % latest_crash(run_dir))
            return 2
        offset, lines = log_lines(run_dir, offset)
        for line in lines:
            if (line.startswith(("arrived", "stuck", "route", "cutscene", "stop", "action", "piece end", "shoot", "use", "boost",
                                 "clear: done", "clear: gave up"))
                    or (line.startswith("fight") and "yaw error" not in line)):
                print("  " + line, flush=True)
            # Progress: a later segment (a new piece after a cutscene starts
            # far from its end), or 300 units nearer the end of this one.
            m = re.search(r"seg (\d+)/", line)
            if m and int(m.group(1)) > seg:
                seg, best, best_at = int(m.group(1)), None, time.time()
                moved_at = best_at
            # Pressing A at a thing that does not react, or shooting at no
            # effect, is no progress: only what got somewhere counts. A
            # matinee has its own limit in the game (no more lines after it).
            # A cutscene counts for so long only: a skip that does not end it, or a
            # background matinee that plays on, is no progress.
            if line.startswith("cutscene") and time.time() - moved_at < CUTSCENE_LIMIT:
                best_at = time.time()
            if line.startswith(("aim", "shoot", "use: done", "fight: killed", "clear", "action", "prompt", "boost")):
                best_at = time.time()
            if line.startswith("waiting") and time.time() - shot_at > 3:
                # What holds the player up (a lesson, a scene, game over).
                shot_at = time.time()
                shots += 1
                subprocess.call([sys.executable, os.path.join(TOOLS, "winshot.py"), str(game_pid(run_dir)),
                                 os.path.join(run_dir, "shots", "waiting_%d.png" % shots)], stdout=subprocess.DEVNULL)
            if line.startswith(("waiting", "piece end")):
                # The level still loading (mission.py may return while the
                # front end shows - it has a pawn too): no lack of progress,
                # for up to --stuck * 4 in all.
                if time.time() - start < stuck_secs * 4:
                    best_at = time.time()
            if line.startswith("arrived"):
                print("done in %.0f s" % (time.time() - start))
                return 0
            m = re.search(r"to end (\d+)", line)
            if m:
                last = line
                d = int(m.group(1))
                if best is None or d < best - 300:
                    best, best_at = d, time.time()
                    moved_at = best_at
        if time.time() - best_at > stuck_secs:
            break
    shot = picture(run_dir, "autopilot_stuck")
    print("no progress: %s" % (last or "no position in autopilot.log"))
    print("picture: %s" % shot)
    send(run_dir, "stop\n")
    return 1


def clear(run_dir, radius, timeout):
    try:
        offset = os.path.getsize(os.path.join(run_dir, "autopilot.log"))
    except OSError:
        offset = 0
    send(run_dir, "clear %g\n" % radius)
    start = time.time()
    while time.time() - start < timeout:
        time.sleep(0.5)
        offset, lines = log_lines(run_dir, offset)
        for line in lines:
            if line.startswith("fight") and "yaw error" not in line or line.startswith("clear"):
                print("  " + line, flush=True)
            if line.startswith("clear: done"):
                print("done in %.0f s" % (time.time() - start))
                return 0
            if line.startswith("clear: gave up"):
                break
        else:
            continue
        break
    print("picture: %s" % picture(run_dir, "autopilot_stuck"))
    send(run_dir, "stop\n")
    return 1


def save(run_dir, name):
    src = os.path.join(run_dir, "autopilot_record.path")
    if not os.path.isfile(src):
        sys.exit("no recording in %s (nothing played yet?)" % run_dir)
    os.makedirs(ROUTES, exist_ok=True)
    out = os.path.join(ROUTES, name + ".path")
    text = open(src).read()
    with open(out, "w") as f:
        f.write(text)
    # The game's log of the recording (jumps, respawns, presses) next to it.
    log = os.path.join(run_dir, "autopilot.log")
    if os.path.isfile(log):
        with open(os.path.join(ROUTES, name + ".record.log"), "w") as f:
            f.write(open(log, errors="replace").read())
    points = sum(len(line.split()) == 3 for line in text.splitlines() if not line.startswith("#"))
    presses = sum(len(line.split()) == 4 for line in text.splitlines() if not line.startswith("#"))
    print("%d points, %d presses -> %s" % (points, presses, out))


def record(run_dir, checkpoint):
    try:
        os.remove(os.path.join(run_dir, "autopilot_record.path"))
    except OSError:
        pass
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), checkpoint, "--dir", run_dir,
                            "--ao2_autopilot_record=true"])
    if code:
        sys.exit(code)
    pid = game_pid(run_dir)
    print("recording: play %s in the game window; close it when done" % checkpoint, flush=True)
    while "ao40recomp" in subprocess.run(["tasklist", "/fi", "pid eq %d" % pid, "/fo", "csv", "/nh"],
                                         capture_output=True, text=True).stdout:
        time.sleep(2)
    save(run_dir, checkpoint)


def partner_controller(mem):
    """The AI partner's controller (class AO2Partner itself; JB and the civilians are other AI classes), 0 if none."""
    from ue3probe import objects
    for o in objects(mem):
        if mem.oname(mem.u32(o + 52)) == "AO2Partner" and not mem.oname(o).startswith("Default__"):
            return o
    return 0


def place_of(mem, controller):
    pawn = mem.u32(controller + 528) if controller else None
    raw = mem.read(pawn + 240, 12) if pawn else None
    return struct.unpack(">3f", raw) if raw else None


def dist(a, b):
    return ((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5


def trace(run_dir, name, points, step):
    from ue3probe import Mem
    mem = Mem(game_pid(run_dir))
    _, pts = load_route(points)
    partner = partner_controller(mem)
    if not partner:
        sys.exit("no AI partner (AO2Partner) in this game")
    console = os.path.join(run_dir, "console.txt")
    walked = []

    def sample():
        p = place_of(mem, partner)
        if p and (not walked or dist(p, walked[-1]) >= step):
            if walked and dist(p, walked[-1]) > 1500:
                print("  partner jumped to (%.0f %.0f %.0f)" % p, flush=True)
            walked.append(p)
        return p

    for n, (x, y, z) in enumerate(pts, 1):
        with open(console, "w") as f:
            f.write("teleport %g %g %g\n" % (x, y, z))
        deadline = time.time() + 60
        p = None
        while time.time() < deadline:
            time.sleep(0.25)
            p = sample()
            here = player_place(mem)
            if p and here and not os.path.exists(console) and dist(p, here) < 350:
                break
        else:
            print("point %d: the partner did not come in 60 s" % n, flush=True)
        print("point %d (%g %g %g): partner at %s, %d points" % (n, x, y, z, p and "%.0f %.0f %.0f" % p, len(walked)),
              flush=True)
    out = os.path.join(ROUTES, name + ".path")
    with open(out, "w") as f:
        f.write("# traced %s: the AI partner's way along %s\n" % (time.strftime("%Y-%m-%d %H:%M"), points))
        f.writelines("%.1f %.1f %.1f\n" % p for p in walked)
    print("%d points -> %s" % (len(walked), out))


def main():
    args = sys.argv[1:]
    run_dir = os.path.abspath(option(args, "--dir", os.path.join(ROOT, "work", "run")))
    timeout = option(args, "--timeout", 900.0, float)
    stuck_secs = option(args, "--stuck", 30.0, float)
    if not args:
        sys.exit(__doc__)
    cmd = args.pop(0)
    if cmd == "run" and args:
        checkpoint = args.pop(0)
        route = option(args, "--route", checkpoint)
        load_route(route)
        god = flag(args, "--god")
        fresh = flag(args, "--fresh") or args  # game flags need a new process
        if fresh or not load_in_running_game(run_dir, checkpoint):
            flags = ["--god", "--ao2_god_partner=true", "--ao2_infinite_ammo=true"] if god else []
            code = subprocess.call([sys.executable, os.path.join(TOOLS, "mission.py"), checkpoint, "--dir", run_dir]
                                   + flags + args)
            if code:
                sys.exit(code)
        sys.exit(go(run_dir, route, timeout, stuck_secs))
    elif cmd == "go" and args:
        sys.exit(go(run_dir, args[0], timeout, stuck_secs))
    elif cmd == "clear":
        sys.exit(clear(run_dir, float(args[0]) if args else 3000.0, timeout))
    elif cmd == "follow":
        send(run_dir, "follow\n")
    elif cmd == "stop":
        send(run_dir, "stop\n")
    elif cmd == "record" and args:
        record(run_dir, args[0])
    elif cmd == "save" and args:
        save(run_dir, args[0])
    elif cmd == "trace" and len(args) >= 2:
        trace(run_dir, args[0], args[1], option(args, "--step", 100.0, float))
    elif cmd == "where":
        from ue3probe import Mem
        p = player_place(Mem(game_pid(run_dir)))
        print("%.1f %.1f %.1f" % p if p else "no player")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
