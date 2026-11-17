"""Starts the game in a test window that does not take the focus.

  python run.py [--dir work\\run] [--exe PATH] [--foreground] [game flags...]   -> prints the pid

By default the window stays under every other window (tools\\bgwindow.py)
and the sound is muted, so the user can keep working or playing;
--foreground leaves it a normal window with sound.
  python run.py stop                                             -> ends every ao40recomp.exe

The working directory (logs, native_gpu.log, capture\\, input.script,
capture.trigger) is <repo>\\work\\run; the profile and cache live inside it,
so nothing of the user's is touched. --exe runs another build (another copy
of the game folder, e.g. to compare it with this one); its assets are read
from the folder it is in.
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "port", "out", "build", "win-amd64-release", "ao40recomp.exe")


def main():
    args = sys.argv[1:]
    if args[:1] == ["stop"]:
        subprocess.call(["taskkill", "/f", "/im", "ao40recomp.exe"])
        return
    run_dir = os.path.join(ROOT, "work", "run")
    if args[:1] == ["--dir"]:
        run_dir = os.path.abspath(args[1])
        args = args[2:]
    exe = EXE
    if "--exe" in args:
        i = args.index("--exe")
        exe = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    # --foreground: a normal test window with sound; by default it stays
    # under the user's windows and is muted.
    background = "--foreground" not in args
    args = [a for a in args if a != "--foreground"]
    os.makedirs(run_dir, exist_ok=True)
    cmd = [exe, "--log_to_files=true", "--fullscreen=false", "--window_width=1280", "--window_height=720",
           "--ao2_audio_mute=" + ("true" if background else "false"),
           "--user_data_root=" + os.path.join(run_dir, "user"), "--cache_root=" + os.path.join(run_dir, "cache")]
    given = {a.split("=")[0] for a in args}
    cmd = [c for c in cmd if c.split("=")[0] not in given] + args
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 4  # SW_SHOWNOACTIVE
    env = dict(os.environ)
    env["SDL_WINDOW_ACTIVATE_WHEN_SHOWN"] = "0"  # SDL3 hint: do not take the focus when shown
    p = subprocess.Popen(cmd, cwd=run_dir, creationflags=0x00000008 | 0x00000200, startupinfo=si, env=env)
    if background:
        # Under every other window for as long as it runs (bgwindow.py).
        subprocess.Popen([sys.executable, os.path.join(ROOT, "tools", "bgwindow.py"), str(p.pid)],
                         creationflags=0x00000008 | 0x00000200 | 0x08000000)
    print(p.pid)


main()
