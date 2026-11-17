"""Starts the game straight into a campaign checkpoint, in one command.

  python mission.py CHECKPOINT [--god] [--speed X] [--cutscenes] [--event NAME] [--dir work\\run] [game flags...]
  python mission.py stop [--dir work\\run]

CHECKPOINT: a file of port\\assets\\AO3Game\\Checkpoints (01_00 ... 07_03; the
F1 menu lists them with the game's names). The game starts in a test window
(run.py: its own profile and cache in the working folder), skips the startup
movies and the title screen, loads the checkpoint (--ao2_start_checkpoint)
and this script returns once the level is playable, printing the pid.

--god        god mode (ao2_god_mode)
--speed X    game speed (ao2_game_speed)
--cutscenes  keep the level's cutscenes (skipped by default)
--event NAME fires the level's Kismet console event NAME ("causeevent NAME")
             once the checkpoint's intro is over (its matinee's end in
             cutscene_skip.log); keeps the cutscenes. Known:
             JB_gear (01_00: the meeting at the gate, SE_02_JB_gear)

Only the game this script started before (its pid in <dir>\\game.pid) is
stopped first - never the user's own instances.
"""
import os
import shutil
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)


def stop(run_dir):
    pid_file = os.path.join(run_dir, "game.pid")
    try:
        pid = int(open(pid_file).read().strip())
    except (OSError, ValueError):
        return
    out = subprocess.run(["tasklist", "/fi", "pid eq %d" % pid, "/fo", "csv", "/nh"], capture_output=True,
                         text=True, errors="replace").stdout
    if "ao40recomp" in out:
        subprocess.call(["taskkill", "/f", "/pid", str(pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        print("stopped the previous game (pid %d)" % pid)
    os.remove(pid_file)


def main():
    args = sys.argv[1:]
    run_dir = os.path.join(ROOT, "work", "run")
    if "--dir" in args:
        i = args.index("--dir")
        run_dir = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    if not args:
        sys.exit(__doc__)
    if args[0] == "stop":
        stop(run_dir)
        return
    checkpoint = args.pop(0)
    # The disc's checkpoints, or the DLC's (Chapters of Deceit: 08_xx, 09_xx) in the test profile's
    # content folder <dir>\user\0000000000000000\454108D8\00000002\<package>.
    dlc_root = os.path.join(run_dir, "user", "0000000000000000", "454108D8", "00000002")
    places = [os.path.join(ROOT, "port", "assets", "AO3Game", "Checkpoints")]
    if os.path.isdir(dlc_root):
        places += [os.path.join(dlc_root, p, "AO3Game", "Checkpoints") for p in os.listdir(dlc_root)]
    if not any(os.path.isfile(os.path.join(p, checkpoint)) for p in places):
        sys.exit("no checkpoint %s in port\\assets\\AO3Game\\Checkpoints or the DLC in %s" % (checkpoint, dlc_root))
    flags = ["--ao2_start_checkpoint=" + checkpoint, "--ao2_skip_startup_movies=true"]
    event = None
    if "--event" in args:
        i = args.index("--event")
        event = args[i + 1]
        del args[i:i + 2]
    if "--cutscenes" in args or event:
        if "--cutscenes" in args:
            args.remove("--cutscenes")
    else:
        flags.append("--ao2_auto_skip_cutscenes=true")
    if "--god" in args:
        args.remove("--god")
        flags.append("--ao2_god_mode=true")
    if "--speed" in args:
        i = args.index("--speed")
        flags.append("--ao2_game_speed=" + args[i + 1])
        del args[i:i + 2]

    stop(run_dir)
    os.makedirs(run_dir, exist_ok=True)
    shutil.rmtree(os.path.join(run_dir, "ring_dump"), ignore_errors=True)
    for name in ("console.txt", "input.script", "capture.trigger", "console_cmd.log", "ring.dump",
                 "cutscene_skip.log"):
        try:
            os.remove(os.path.join(run_dir, name))
        except OSError:
            pass
    out = subprocess.check_output([sys.executable, os.path.join(TOOLS, "run.py"), "--dir", run_dir] + flags + args)
    pid = int(out.decode().strip())
    with open(os.path.join(run_dir, "game.pid"), "w") as f:
        f.write(str(pid))
    print("pid %d, loading %s (%s)" % (pid, checkpoint, run_dir))
    # The title screen has a pawn too: first the travel to the checkpoint
    # (console_cmd.log), then the old level gone and the new one playable.
    log = os.path.join(run_dir, "console_cmd.log")
    deadline = time.time() + 240
    while time.time() < deadline:
        try:
            if "CheckpointToLoad=" + checkpoint in open(log, encoding="utf-8", errors="replace").read():
                break
        except OSError:
            pass
        time.sleep(0.5)
    else:
        sys.exit("no travel to %s in 240 s" % checkpoint)
    code = subprocess.call([sys.executable, os.path.join(TOOLS, "waitgame.py"), str(pid), "90", "--gone"])
    if code == 0 and event:
        # The checkpoint's intro cutscene plays first (a matinee, about 25 s
        # in 01_00; an event sent meanwhile is lost): the first matinee that
        # ends in cutscene_skip.log is the intro (the level's looping ones
        # never end).
        log = os.path.join(run_dir, "cutscene_skip.log")
        deadline = time.time() + 90
        while time.time() < deadline:
            try:
                if b"cinematic: matinee end" in open(log, "rb").read():
                    break
            except OSError:
                pass
            time.sleep(0.25)
        else:
            print("no intro end in 90 s, sending the event anyway")
        time.sleep(1)
        with open(os.path.join(run_dir, "console.txt"), "w") as f:
            f.write("causeevent %s\n" % event)
        print("causeevent %s" % event)
    sys.exit(code)


main()
