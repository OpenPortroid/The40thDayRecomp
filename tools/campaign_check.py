"""Check campaign transitions on a dedicated LAN test process started with run.py.

python tools/campaign_check.py PID RUN_DIR [ID ...]
Start the process with --ao2_start_checkpoint=01_00 and a new directory.
The first ID must match that startup flag. This tests travel and pawn state,
not input, objectives, save persistence or absence of overlays.
"""
import argparse
import ctypes
import ctypes.wintypes as wt
from pathlib import Path
import re
import time
from tempfile import NamedTemporaryFile

from waitgame import k32, gameplay

ROOT = Path(__file__).resolve().parents[1]
PRIORITY = ["01_00", "01_01", "01_03", "02_051", "03_01", "05_04", "07_03"]


def checkpoints():
    files = ROOT / "port/assets/AO3Game/Checkpoints"
    ids = sorted(p.name for p in files.iterdir() if p.is_file() and re.fullmatch(r"0[1-7]_[0-9]{2,3}", p.name))
    return [cp for cp in PRIORITY if cp in ids] + [cp for cp in ids if cp not in PRIORITY]


def latest_travel(log, offset, coop=False):
    """Return the last complete travel event after offset, including its position."""
    try:
        stream = log.open("rb")
    except FileNotFoundError:
        return None
    latest = None
    with stream:
        stream.seek(offset)
        for line in stream:
            if not line.endswith(b"\n"):
                continue
            if coop and line.startswith(b"co-op start: "):
                # The event precedes the lobby override. Only the URL on the
                # right is passed to the guest, never the saved checkpoint.
                line = line.partition(b" -> ")[2]
            elif not line.startswith(b"travel event ("):
                continue
            elif coop:
                latest = (stream.tell(), None)
                continue
            ids = [part.split(b"=", 1)[1] for part in line.rstrip().split(b"?")[1:]
                   if part.lower().startswith(b"checkpointtoload=")]
            latest = (stream.tell(), ids[0] if len(ids) == 1 else None)
    return latest


def rendered(stream, minimum):
    # Only count complete rows after the pawn has settled. Loading movies
    # can keep presenting for several seconds after the controller is live.
    consecutive = 0
    run_start = None
    while True:
        start = stream.tell()
        line = stream.readline()
        if not line.endswith(b"\n"):
            stream.seek(start if run_start is None else run_start)
            return None
        columns = line.split(b",")
        if len(columns) == 9 and columns[0].isdigit() and columns[3].isdigit() and int(columns[3]) >= minimum:
            if not consecutive:
                run_start = start
            consecutive += 1
            if consecutive == 3:
                return int(columns[0])
        else:
            consecutive = 0
            run_start = None


def check(handle, directory, cp, startup, min_draws=0, timeout=None, *, coop_offset=None):
    log = directory / "console_cmd.log"
    offset = 0 if startup or not log.exists() else log.stat().st_size
    if coop_offset is not None:
        offset = coop_offset
    elif not startup:
        # On Windows rename fails if the game's previous command is still pending.
        with NamedTemporaryFile("w", dir=directory, encoding="ascii", delete=False) as output:
            command = Path(output.name)
            output.write("checkpoint " + cp + "\n")
        try:
            command.rename(directory / "console.txt")
        finally:
            command.unlink(missing_ok=True)
    start = time.monotonic()
    event = gone = False
    cursor = offset
    settled_pawn = None
    since = None
    commands = directory / "native_commands.csv"
    render_offset = None
    while time.monotonic() - start < (timeout or (180 if startup else 90)):
        code = wt.DWORD()
        if not k32.GetExitCodeProcess(handle, ctypes.byref(code)) or code.value != 259:
            raise SystemExit(f"{cp} process unavailable, code {code.value}")
        latest = latest_travel(log, cursor, coop=coop_offset is not None)
        if latest is not None:
            cursor, target = latest
            event = target == cp.encode()
            gone = False
            since = render_offset = None
        sample = gameplay(handle)
        if event and sample is not None and not sample[0]:
            gone = True
        now = time.monotonic()
        if gone and sample is not None and sample[1]:
            if since is None or settled_pawn != sample[0]:
                settled_pawn = sample[0]
                since = now
                render_offset = None
            if now - since >= 2:
                result = f"{cp} pass offset={offset} elapsed={now-start:.1f}s"
                if not min_draws:
                    return result
                if commands.exists():
                    with commands.open("rb") as stream:
                        if render_offset is None:
                            stream.seek(0, 2)
                            render_offset = stream.tell()
                            if render_offset:
                                stream.seek(render_offset - 1)
                                if stream.read(1) != b"\n":
                                    # Ignore a row already in progress when the pawn settled.
                                    if not stream.readline().endswith(b"\n"):
                                        time.sleep(0.1)
                                        continue
                                    render_offset = stream.tell()
                        stream.seek(render_offset)
                        frame = rendered(stream, min_draws)
                        render_offset = stream.tell()
                    if frame is not None:
                        return f"{result} render_frame={frame}"
        else:
            since = None
            render_offset = None
        time.sleep(0.1)
    raise SystemExit(f"{cp} timeout offset={offset} event={event} gone={gone} min_draws={min_draws}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pid", type=int)
    parser.add_argument("directory", type=Path)
    parser.add_argument("ids", nargs="*")
    parser.add_argument("--resume", choices=checkpoints(),
                        help="send a new travel to this ID and continue through the remaining list")
    parser.add_argument("--min-draws", type=int, default=0,
                        help="also wait for three busy frames (needs --ao2_native_gpu_frame_log=true)")
    args = parser.parse_args()
    valid = checkpoints()
    if args.min_draws < 0:
        parser.error("--min-draws cannot be negative")
    if args.resume and args.ids:
        parser.error("--resume uses the default checkpoint order")
    if args.resume:
        valid = valid[valid.index(args.resume):]
    ids = args.ids or valid
    if not ids or set(ids) - set(valid):
        parser.error("expected installed campaign checkpoints from chapters 01-07")
    handle = k32.OpenProcess(0x1410, False, args.pid)
    if not handle:
        parser.error("cannot open test process")
    print(f"pid={args.pid} directory={args.directory} count={len(ids)}", flush=True)
    try:
        for i, cp in enumerate(ids):
            print(check(handle, args.directory, cp, i == 0 and not args.resume, args.min_draws), flush=True)
    finally:
        k32.CloseHandle(handle)


if __name__ == "__main__":
    main()
