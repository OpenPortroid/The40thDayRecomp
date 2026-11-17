"""Starts the game in a test window that does not take the focus.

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
    os.makedirs(run_dir, exist_ok=True)
    cmd = [exe, "--log_to_files=true", "--fullscreen=false", "--window_width=1280", "--window_height=720",
           "--user_data_root=" + os.path.join(run_dir, "user"), "--cache_root=" + os.path.join(run_dir, "cache")]
    given = {a.split("=")[0] for a in args}
    cmd = [c for c in cmd if c.split("=")[0] not in given] + args
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 4  # SW_SHOWNOACTIVE
    env = dict(os.environ)
    env["SDL_WINDOW_ACTIVATE_WHEN_SHOWN"] = "0"  # SDL3 hint: do not take the focus when shown
    p = subprocess.Popen(cmd, cwd=run_dir, creationflags=0x00000008 | 0x00000200, startupinfo=si, env=env)
    print(p.pid)


main()
