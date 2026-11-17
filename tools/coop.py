"""Online co-op test bench on one PC: two game instances, A hosts, B joins.

  python coop.py start [game flags...]   -> stops every instance, starts A and B
  python coop.py boot [game flags...]    -> start, then both to the main menu
                                            (signed in to the EA server)
  python coop.py private                 -> from the main menu: A opens a private
                                            lobby and invites B, B accepts
  python coop.py public                  -> from the main menu: A opens a public
                                            lobby, B finds it
  python coop.py play                    -> from the lobby: both ready, A starts
  python coop.py mission CHECKPOINT [game flags...]
                                         -> all of it in one go: boot, private
                                            lobby, start - the game begins at
                                            CHECKPOINT (ao2_coop_start_checkpoint
                                            on both); returns once both play
  python coop.py stop                    -> stops A and B
  python coop.py A NAME [--wait SEC] [steps...]   -> step.py in A's folder
  python coop.py B NAME [--wait SEC] [steps...]

Each instance has its own working directory work\\run<A|B> (logs,
input.script, capture.trigger, profile) and its own loopback address
(A = 127.0.0.1 with the built-in EA server, B = 127.0.0.2 pointed at A).
Only the instances this script started (their pids in work\\run<A|B>\\game.pid)
are stopped - never the user's own game.
"""
import os
import re
import shutil
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
IPS = {"A": "127.0.0.1", "B": "127.0.0.2"}
SLOW = 1  # the menu steps' waits: the menus take twice as long at a 30 FPS target


def run_dir(name):
    return os.path.join(ROOT, "work", "run" + name)


def pid_of(name):
    try:
        return int(open(os.path.join(run_dir(name), "game.pid")).read().strip())
    except (OSError, ValueError):
        return 0


def stop():
    for name in IPS:
        pid = pid_of(name)
        out = subprocess.run(["tasklist", "/fi", "pid eq %d" % pid, "/fo", "csv", "/nh"], capture_output=True,
                             text=True, errors="replace").stdout if pid else ""
        if "ao40recomp" in out:
            subprocess.call(["taskkill", "/f", "/pid", str(pid)], stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
            print(name, "stopped (pid %d)" % pid)


def start(flags):
    stop()
    time.sleep(2)  # the stopped games let go of their logs
    src = os.path.join(ROOT, "work", "run")
    for name, ip in IPS.items():
        d = run_dir(name)
        os.makedirs(d, exist_ok=True)
        for f in os.listdir(d):
            if f.endswith((".log", ".dmp", ".trigger", ".script")) or f.startswith("crash_"):
                os.remove(os.path.join(d, f))
        for sub in ("user", "shader_cache"):
            if not os.path.exists(os.path.join(d, sub)) and os.path.exists(os.path.join(src, sub)):
                shutil.copytree(os.path.join(src, sub), os.path.join(d, sub))
        args = ["--net_bind_ip=" + ip, "--net_gamertag=Player" + name, "--ao2_net_mode=lan"]
        args.append("--ao2_coop_server=true" if name == "A" else "--ao2_coop_host=" + IPS["A"])
        # A flag given here replaces the default one (the game takes a flag once).
        given = {f.split("=")[0] for f in flags}
        args = [a for a in args if a.split("=")[0] not in given]
        out = subprocess.check_output([sys.executable, os.path.join(TOOLS, "run.py"), "--dir", d] + args + flags)
        with open(os.path.join(d, "game.pid"), "w") as f:
            f.write(out.decode().strip())
        print(name, "pid", out.decode().strip(), ip, d)


def server_log_path():
    """A's built-in server, or a server of its own (AO2_SERVER_LOG: its
    ea_server.log, e.g. the OpenPortroid server run with --tunnel-port)."""
    return os.environ.get("AO2_SERVER_LOG") or os.path.join(run_dir("A"), "ea_server.log")


def logged_in(name):
    """The EA server (in A) has seen this player's login: it is past the title screen."""
    try:
        log = open(server_log_path(), encoding="utf-8", errors="replace").read()
    except OSError:
        return False
    return "FESL[Player%s]" % name in log


def boot(flags):
    start(flags)
    time.sleep(40)
    deadline = time.time() + 180
    waiting = list(IPS)
    while waiting and time.time() < deadline:
        for name in list(waiting):
            if logged_in(name):
                waiting.remove(name)
                continue
            with open(os.path.join(run_dir(name), "input.script"), "w") as f:
                f.write("a")
        time.sleep(5)
    print("at the main menu:", "both" if not waiting else "NOT " + ",".join(waiting))


def script(name, steps, wait):
    with open(os.path.join(run_dir(name), "input.script"), "w") as f:
        f.write(re.sub(r"wait(\d+)", lambda m: "wait%d" % (int(m.group(1)) * SLOW), steps))
    time.sleep(wait * SLOW)


def server_log():
    try:
        return open(server_log_path(), encoding="utf-8", errors="replace").read()
    except OSError:
        return ""


def press_until(name, steps, done, tries=4, wait=5):
    """Repeats `steps` (a lost press happens while a screen loads) until done()."""
    for _ in range(tries):
        if done():
            return True
        script(name, steps, wait)
    return done()


# Main menu -> Campaign -> style (Solo, Split-screen, Online Private, Online
# Public) -> save slot -> Continue / New -> (private: character, difficulty)
# -> lobby. The lobby exists once the server has the game (CGAM).
def host(style_downs, attempts=3):
    """Main menu -> A's lobby. The style menu drops presses while it animates
    in (the downs got lost once and A stayed on Solo): slow steps, and on a
    failure back to the main menu (B presses; the title screen's START if it
    went that far) and again."""
    done = lambda: "<- CGAM" in server_log()
    for attempt in range(attempts):
        if attempt:
            print("A's lobby: not open, back to the main menu and again")
            script("A", "b wait2500 b wait2500 b wait2500 start wait5000", 14)
        script("A", "wait500 a wait6000 " + "down wait900 " * style_downs + "a wait5000 a wait5000 a", 20)
        if press_until("A", "a", done, tries=3):
            print("A's lobby: open")
            return True
    print("A's lobby: NOT open")
    return False


def private():
    if not host(2):
        return False
    script("A", "wait3000", 3)  # the server has the game before the lobby is up
    script("A", "x wait2000 invite", 5)  # Invite Friend -> the players window
    script("B", "accept", 6)
    ok = press_until("B", "wait10", lambda: "PlayerB joined" in server_log(), tries=5, wait=3)
    script("B", "a wait4000 a", 9)  # its save slot, then the lobby
    print("B:", "in A's lobby" if ok else "NOT in A's lobby")
    return ok


def public():
    if not host(3):
        return
    # B's save slot -> New (Continue would host B's own game instead of
    # looking for one) -> yes, overwrite.
    script("B", "a wait3500 down down down a wait4000 a wait3000 down down a wait3000 a", 18)
    ok = press_until("B", "wait10", lambda: "PlayerB joined" in server_log(), tries=4, wait=3)
    print("B:", "in A's lobby" if ok else "NOT in A's lobby")


def play():
    """Both in the lobby: ready, start; returns once both play (the intro movie included)."""
    script("B", "a", 3)
    script("A", "a wait3000 a", 6)


def mission(checkpoint, flags):
    """Boot, private lobby, start: both play from `checkpoint`."""
    global SLOW
    SLOW = 2 if any(f.startswith("--ao2_fps_target=") and int(f.split("=")[1]) <= 30 for f in flags) else 1
    if not os.path.isfile(os.path.join(ROOT, "port", "assets", "AO3Game", "Checkpoints", checkpoint)):
        sys.exit("no checkpoint %s in port/assets/AO3Game/Checkpoints" % checkpoint)
    boot(["--ao2_coop_start_checkpoint=" + checkpoint, "--ao2_auto_skip_cutscenes=true"] + flags)
    if not private():
        sys.exit("not both in A's lobby - see work/runA/ea_server.log, coop.py A|B NAME for pictures")
    play()
    # The front end has a pawn too: first each game's travel to the level
    # (console_cmd.log), then the old level gone and the new one playable.
    codes = []
    for name in IPS:
        log = os.path.join(run_dir(name), "console_cmd.log")
        deadline = time.time() + 120
        while time.time() < deadline:
            try:
                if "travel event" in open(log, encoding="utf-8", errors="replace").read():
                    break
            except OSError:
                pass
            time.sleep(0.5)
        print(name, end=": ", flush=True)
        codes.append(subprocess.call([sys.executable, os.path.join(TOOLS, "waitgame.py"), str(pid_of(name)), "300",
                                      "--gone"]))
    for name in IPS:
        try:
            log = open(os.path.join(run_dir(name), "console_cmd.log"), encoding="utf-8", errors="replace").read()
        except OSError:
            log = ""
        start_line = [l for l in log.splitlines() if l.startswith("co-op start:")]
        print(name, start_line[-1] if start_line else "no co-op start rewrite in console_cmd.log")
    sys.exit(max(codes))


def main():
    args = sys.argv[1:]
    if args[0] == "stop":
        stop()
        return
    if args[0] == "mission":
        mission(args[1], args[2:])
        return
    if args[0] in ("private", "public", "play"):
        {"private": private, "public": public, "play": play}[args[0]]()
        return
    if args[0] == "start":
        start(args[1:])
        return
    if args[0] == "boot":
        boot(args[1:])
        return
    name = args[0]
    sys.exit(subprocess.call([sys.executable, os.path.join(TOOLS, "step.py"), args[1], "--dir", run_dir(name)] +
                             args[2:]))


main()
