"""Finds whole-frame shake in a video (record.py) without looking at it.

  python shake.py <video> [--csv out.csv] [--from S] [--to S]

Each frame's shift against the frame before is measured over the middle of
the picture (phase correlation: the whole picture moving, as the camera
does). Shots are split at cuts (the frames no longer correlate). Within a
shot a smooth camera move gives a smooth series of shifts; shake is what is
left after smoothing it (jitter, in pixels of a 1920 wide picture) and the
back-and-forth steps (reversals: a shift against the one before).

Blinks: a part of the picture that changes for a frame and comes back
(flickering geometry, jumping shadows), by tiles.

Frames the same as the one before (the capture got no new picture) are
counted as repeats and left out of the shifts.
"""
import json
import subprocess
import sys

import numpy as np

W = 384             # analysis width (pixels)
SCALE = 1920.0 / W  # reported in pixels of a 1920 wide picture
CUT_PEAK = 0.04     # correlation peak below this: a cut
REPEAT_DIFF = 0.25  # mean difference (0..255) below this: the same picture
SMOOTH = 9          # frames in the smoothing window
SHAKE_JITTER = 1.5  # px (1920 wide) RMS left after smoothing: shake
MIN_STEP = 0.5      # px (1920 wide): smaller steps are not counted as reversals
BLUR_RATIO = 0.6    # sharpness under this share of the shot's median: blurred
BLINK_COLS, BLINK_ROWS = 8, 5
BLINK_SCORE = 6.0   # a tile this much (0..255) farther from both neighbours than they are from each other


def frames(path, start, end):
    probe = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "stream=width,height", "-of", "json",
         path]))["streams"][0]
    cw, ch = int(probe["width"] * 0.7), int(probe["height"] * 0.56)
    h = int(round(ch * W / cw / 2)) * 2
    vf = "crop=%d:%d,scale=%d:%d,format=gray" % (cw, ch, W, h)
    times = [float(x.strip(b",")) for x in subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "frame=pts_time", "-of", "csv=p=0",
         path]).split()]
    if start or end:
        times = [t for t in times if t >= (start or 0) - 1e-6 and (not end or t < end)]
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error"]
    if start:
        cmd += ["-ss", str(start)]
    cmd += ["-i", path]
    if end:
        cmd += ["-t", str(end - (start or 0))]
    cmd += ["-vf", vf, "-fps_mode", "passthrough", "-f", "rawvideo", "-"]
    raw = subprocess.run(cmd, capture_output=True, check=True).stdout
    n = len(raw) // (W * h)
    pics = np.frombuffer(raw[:n * W * h], np.uint8).reshape(n, h, W).astype(np.float32)
    return pics, np.array(times[:n])


def shift(fa, fb, window):
    """Shift of b against a (dx, dy) and the correlation peak."""
    a = (fa - fa.mean()) * window
    b = (fb - fb.mean()) * window
    r = np.fft.fft2(b) * np.conj(np.fft.fft2(a))
    r /= np.abs(r) + 1e-9
    c = np.fft.ifft2(r).real
    iy, ix = np.unravel_index(np.argmax(c), c.shape)
    peak = c[iy, ix]

    def sub(m, p, q):  # parabolic peak between the neighbours
        d = m - 2 * p + q
        return 0.0 if abs(d) < 1e-12 else 0.5 * (m - q) / d

    h, w = c.shape
    dx = ix + sub(c[iy, ix - 1], peak, c[iy, (ix + 1) % w])
    dy = iy + sub(c[iy - 1, ix], peak, c[(iy + 1) % h, ix])
    if dx > w / 2:
        dx -= w
    if dy > h / 2:
        dy -= h
    return dx, dy, peak


def main():
    args = sys.argv[1:]
    opts = {}
    for k in ("--csv", "--from", "--to"):
        if k in args:
            i = args.index(k)
            opts[k] = args[i + 1]
            del args[i:i + 2]
    if len(args) != 1:
        sys.exit(__doc__)
    pics, times = frames(args[0], float(opts.get("--from", 0)), float(opts["--to"]) if "--to" in opts else None)
    if len(pics) < 3:
        sys.exit("too few frames")
    window = np.outer(np.hanning(pics.shape[1]), np.hanning(pics.shape[2])).astype(np.float32)

    rows = []  # time, dx, dy, peak, repeat, cut
    last = 0
    for i in range(1, len(pics)):
        diff = float(np.abs(pics[i] - pics[last]).mean())
        if diff < REPEAT_DIFF:
            rows.append((times[i], 0.0, 0.0, 1.0, True, False))
            continue
        dx, dy, peak = shift(pics[last], pics[i], window)
        rows.append((times[i], dx * SCALE, dy * SCALE, peak, False, peak < CUT_PEAK))
        last = i

    if "--csv" in opts:
        with open(opts["--csv"], "w") as f:
            f.write("time,dx,dy,peak,repeat,cut\n")
            for r in rows:
                f.write("%.4f,%.3f,%.3f,%.3f,%d,%d\n" % (r[0], r[1], r[2], r[3], r[4], r[5]))

    # Shots: runs of new pictures between cuts.
    shots, cur = [], []
    for r in rows:
        if r[5]:
            if cur:
                shots.append(cur)
            cur = []
        elif not r[4]:
            cur.append(r)
    if cur:
        shots.append(cur)

    repeats = sum(r[4] for r in rows)
    span = times[-1] - times[0]
    print("%s: %d frames over %.1f s (%.0f fps), %d repeats, %d cuts" % (
        args[0], len(pics), span, len(pics) / max(span, 1e-6), repeats, sum(r[5] for r in rows)))
    print("%-15s %6s %8s %9s %9s %7s  %s" % ("shot (s)", "frames", "speed", "jitter", "reversals", "max", ""))
    total_shake = 0.0
    for s in shots:
        if len(s) < SMOOTH + 2:
            continue
        t = np.array([r[0] for r in s])
        d = np.array([[r[1], r[2]] for r in s])
        k = np.ones(SMOOTH) / SMOOTH
        smooth = np.stack([np.convolve(np.pad(d[:, j], SMOOTH // 2, mode="edge"), k, mode="valid")
                           for j in range(2)], 1)
        res = d - smooth
        jitter = float(np.sqrt((res ** 2).sum(1).mean()))
        mag = np.linalg.norm(d, axis=1)
        dots = (d[1:] * d[:-1]).sum(1)
        rev = int(((dots < 0) & (mag[1:] > MIN_STEP) & (mag[:-1] > MIN_STEP)).sum())
        dur = max(t[-1] - t[0], 1e-6)
        speed = float(mag.mean() / np.diff(t).mean()) if len(t) > 1 else 0.0
        shake = jitter > SHAKE_JITTER
        total_shake += dur if shake else 0
        print("%6.2f-%-8.2f %6d %7.0f/s %7.2fpx %6.1f/s %6.1fpx  %s" % (
            t[0], t[-1], len(s), speed, jitter, rev / dur, float(np.linalg.norm(res, axis=1).max()),
            "SHAKE" if shake else ""))
    print("shaking: %.1f s of %.1f s" % (total_shake, span))
    blinks(pics, times, rows)
    blurs(pics, times, shots)


def blurs(pics, times, shots):
    """Blurred frames (motion blur, doubled pictures): sharpness (mean
    squared Laplacian) well below the shot's own."""
    index = {t: i for i, t in enumerate(times)}

    def sharpness(x):
        lap = 4 * x[1:-1, 1:-1] - x[:-2, 1:-1] - x[2:, 1:-1] - x[1:-1, :-2] - x[1:-1, 2:]
        return float((lap ** 2).mean())

    found = []
    for s in shots:
        if len(s) < SMOOTH + 2:
            continue
        t = [r[0] for r in s]
        sh = np.array([sharpness(pics[index[x]]) for x in t])
        ref = np.median(sh)
        low = sh < ref * BLUR_RATIO
        i = 0
        while i < len(t):
            if low[i]:
                j = i
                while j + 1 < len(t) and low[j + 1]:
                    j += 1
                found.append((t[i], t[j], j - i + 1, float(sh[i:j + 1].min() / ref)))
                i = j + 1
            else:
                i += 1
    print("blurred: %d runs (sharpness under %d%% of the shot's median)" % (len(found), BLUR_RATIO * 100))
    for f in found:
        print("  %7.2f-%-7.2f %3d frames, down to %d%%" % (f[0], f[1], f[2], f[3] * 100))


def blinks(pics, times, rows):
    """Parts of the picture that change for a frame or two and come back
    (flickering geometry, shadows jumping): a tile far from both of its
    neighbours in time while the neighbours are close to each other."""
    keep = [0] + [i + 1 for i, r in enumerate(rows) if not r[4]]
    cut_after = {i + 1 for i, r in enumerate(rows) if r[5]}
    th, tw = pics.shape[1] // BLINK_ROWS, pics.shape[2] // BLINK_COLS

    def tiles(x):
        x = x[:th * BLINK_ROWS, :tw * BLINK_COLS]
        return x.reshape(BLINK_ROWS, th, BLINK_COLS, tw).mean((1, 3))

    events = []
    for k in range(1, len(keep) - 1):
        p, i, n = keep[k - 1], keep[k], keep[k + 1]
        if i in cut_after or n in cut_after:
            continue
        a = tiles(np.abs(pics[i] - pics[p]))
        b = tiles(np.abs(pics[n] - pics[i]))
        c = tiles(np.abs(pics[n] - pics[p]))
        score = np.minimum(a, b) - c
        y, x = np.unravel_index(np.argmax(score), score.shape)
        if score[y, x] > BLINK_SCORE:
            events.append((times[i], int(x), int(y), float(score[y, x]), int((score > BLINK_SCORE).sum())))
    # One line per burst (events closer than 0.25 s).
    bursts = []
    for e in events:
        if bursts and e[0] - bursts[-1][-1][0] < 0.25:
            bursts[-1].append(e)
        else:
            bursts.append([e])
    print("blinks: %d frames in %d bursts (tile = column,row of a %dx%d grid over the middle of the picture)" % (
        len(events), len(bursts), BLINK_COLS, BLINK_ROWS))
    for b in bursts:
        top = max(b, key=lambda e: e[3])
        print("  %7.2f-%-7.2f %3d frames, strongest %5.1f at tile %d,%d (%d tiles)" % (
            b[0][0], b[-1][0], len(b), top[3], top[1], top[2], top[4]))


main()
