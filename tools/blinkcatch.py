"""Catches blinks live and has the game write the draws of those frames.

  python blinkcatch.py <pid> <seconds> [--until-cutscene-end] [--dir work\\run] [--score S] [--tiles N]

The game must run with --ao2_native_gpu_trace_ring=N (mission.py passes game
flags on): it keeps a short record of the draws of the last N frames and
stamps each picture's frame number at the top right. This script watches the
window (gfxcapture, as record.py), finds blinks the way shake.py does (a tile
of the middle of the picture far from both neighbours in time while they are
close to each other) and writes their frame numbers (the frame before, the
blink, the frame after) to <dir>\\ring.dump. The game then writes those frames
to <dir>\\ring_dump\\frame_<n>.txt; the pictures go there too (blink_<n>.pgm,
grey). Compare the blink's draws with its neighbours' with ringdiff.py.

--until-cutscene-end  stop when the playing cutscene ends (a matinee started
         after this script did ends, cutscene_end.py); <seconds> is then the longest it waits
--score  tile score of a blink (0..255, default 20; shake.py counts from 6)
--tiles  tiles over the score (default 3)
"""
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes

import numpy as np

from cutscene_end import CutsceneEnd

user32 = ctypes.windll.user32
VW = 640                # capture width; a stamp block is 640/80 = 8 pixels wide
COLS, ROWS = 8, 5
REPEAT_DIFF = 0.25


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


def stamp(pic):
    """The frame number StampFrameNumber (renderer.cpp) put on the picture,
    or None when the checksum does not match."""
    bh = 2 * VW // 80  # block height in capture pixels (2/80 of the window width)
    y0, y1 = bh // 4, bh * 3 // 4
    bits = 0
    for i in range(24):
        x = VW - (25 - i) * 8 + 4
        bits = (bits << 1) | int(pic[y0:y1, x - 2:x + 2].mean() > 128)
    number, check = bits >> 4, bits & 0xF
    total = sum((number >> s) & 0xF for s in range(0, 20, 4)) & 0xF
    return number if total == check else None


def main():
    args = sys.argv[1:]
    until_end = "--until-cutscene-end" in args
    if until_end:
        args.remove("--until-cutscene-end")
    opts = {"--dir": os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "work", "run"),
            "--score": "20", "--tiles": "3"}
    for k in list(opts):
        if k in args:
            i = args.index(k)
            opts[k] = args[i + 1]
            del args[i:i + 2]
    if len(args) != 2:
        sys.exit(__doc__)
    pid, seconds = int(args[0]), float(args[1])
    run_dir, min_score, min_tiles = opts["--dir"], float(opts["--score"]), int(opts["--tiles"])
    hwnd = find_window(pid)
    if not hwnd:
        sys.exit("no window of pid %d" % pid)
    rect = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    vh = int(round(VW * rect.bottom / rect.right / 2)) * 2
    out_dir = os.path.join(run_dir, "ring_dump")
    os.makedirs(out_dir, exist_ok=True)
    source = "gfxcapture=hwnd=%d:max_framerate=240:capture_cursor=0,hwdownload,format=bgra,scale=%d:%d,format=gray" % (
        hwnd, VW, vh)
    ff = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "error", "-filter_complex", source,
                           "-fps_mode", "passthrough", "-f", "rawvideo", "-"], stdout=subprocess.PIPE)
    size = VW * vh
    cw, ch = int(VW * 0.7), int(vh * 0.56)
    cx, cy = (VW - cw) // 2, (vh - ch) // 2
    th, tw = ch // ROWS, cw // COLS

    def tiles(x):
        return x[:th * ROWS, :tw * COLS].reshape(ROWS, th, COLS, tw).mean((1, 3))

    watch = CutsceneEnd(run_dir)
    stop_at = time.time() + seconds
    recent = []  # (number, full picture, middle) of the last new pictures
    frames = unstamped = blinks = 0
    while True:
        raw = ff.stdout.read(size)
        if len(raw) < size:
            break
        frames += 1
        if time.time() >= stop_at:
            break
        if until_end and frames % 30 == 0 and watch.over():
            print("cutscene over after %.1f s (%s ended)" % (seconds - (stop_at - time.time()), watch.ended), flush=True)
            break
        pic = np.frombuffer(raw, np.uint8).reshape(vh, VW)
        mid = pic[cy:cy + ch, cx:cx + cw].astype(np.float32)
        if recent and float(np.abs(mid - recent[-1][2]).mean()) < REPEAT_DIFF:
            continue
        number = stamp(pic)
        if number is None:
            unstamped += 1
        recent = (recent + [(number, pic, mid)])[-3:]
        if len(recent) < 3 or any(r[0] is None for r in recent):
            continue
        (pn, pp, pm), (n, ip, im), (nn, np_, nm) = recent
        a = tiles(np.abs(im - pm))
        b = tiles(np.abs(nm - im))
        c = tiles(np.abs(nm - pm))
        score = np.minimum(a, b) - c
        strong = int((score > min_score).sum())
        if strong < min_tiles:
            continue
        blinks += 1
        y, x = np.unravel_index(np.argmax(score), score.shape)
        print("blink: frame %d (between %d and %d), strongest %.1f at tile %d,%d (%d tiles)" % (
            n, pn, nn, float(score[y, x]), x, y, strong), flush=True)
        with open(os.path.join(run_dir, "ring.dump"), "a") as f:
            f.write(" %d %d %d\n" % (pn, n, nn))
        for num, p in ((pn, pp), (n, ip), (nn, np_)):
            with open(os.path.join(out_dir, "blink_%d.pgm" % num), "wb") as f:
                f.write(b"P5 %d %d 255\n" % (VW, vh) + p.tobytes())
    ff.kill()
    ff.wait()
    print("%d frames watched, %d without a readable stamp, %d blinks" % (frames, unstamped, blinks))


main()
