"""Records a game window to a video: every frame the window presents, also
when the window is covered (Windows Graphics Capture, ffmpeg's gfxcapture).

  python record.py <pid> <out.mkv> <seconds> [--width W] [--until-cutscene-end]

640 pixels wide by default (enough for shake.py), x264 crf 14 (about 1 MB/s), the
real capture times as the frame timestamps (a frame comes when the game
presents one).

--until-cutscene-end stops when the playing cutscene ends (a matinee started after
recording began ends: cutscene_skip.log next to the game, the game's working folder work\run);
<seconds> is then the longest it records.
"""
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

from cutscene_end import CutsceneEnd

user32 = ctypes.windll.user32


def find_window(pid):
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd) and user32.GetWindowTextLengthW(hwnd) > 0:
            found.append(hwnd)
        return True

    user32.EnumWindows(visit, 0)
    return found[0] if found else None


def main():
    args = sys.argv[1:]
    width = 640
    until_end = "--until-cutscene-end" in args
    if until_end:
        args.remove("--until-cutscene-end")
    if "--width" in args:
        i = args.index("--width")
        width = int(args[i + 1])
        del args[i:i + 2]
    if len(args) != 3:
        sys.exit(__doc__)
    pid, out, seconds = int(args[0]), args[1], float(args[2])
    hwnd = find_window(pid)
    if not hwnd:
        sys.exit("no window of pid %d" % pid)
    source = "gfxcapture=hwnd=%d:max_framerate=240:capture_cursor=0,hwdownload,format=bgra,scale=%d:-2" % (hwnd, width)
    watch = CutsceneEnd(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "work", "run"))
    ff = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-filter_complex", source,
                           "-t", str(seconds), "-c:v", "libx264", "-preset", "ultrafast", "-crf", "14",
                           "-fps_mode", "passthrough", out], stdin=subprocess.PIPE)
    while ff.poll() is None:
        time.sleep(0.25)
        if until_end and watch.over():
            ff.communicate(b"q")  # ffmpeg ends the file properly
            break
    sys.exit(ff.wait())


main()
