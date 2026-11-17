"""Catches what the game's threads did during frame hitches.

  python hitchcatch.py <pid> [--dir work\\run] [seconds=120] [--threads "Main XThread,F8000128,Native GPU commands"]
                       [--min 40] [--top 14]

Samples the stacks of the named threads (round robin, as fast as it can,
~300 per second per thread) into a ring of the last 3 seconds, timed with
perf_counter. native_gpu.log is polled meanwhile: each new "hitch: frame N
interval X ms" line of X >= --min takes the samples of [now - X - 20 ms, now]
(the line is written right after the slow frame is presented). At the end the
hitches' samples are symbolized (llvm-symbolizer, PDBs next to the modules)
and printed per hitch and thread: the samples, the slowest stack walk (a thread in the kernel
cannot be suspended until it comes back: a walk of many ms means that thread
sat in a system call that long, and the stack shows where it came back), the stack seen most often
(innermost 12 frames) and the functions found in most samples (inclusive).
A thread waiting shows up in ntdll/KERNELBASE frames.

Caution (17.11.2026, 02_051): suspending the game's threads makes hitches of
its own (a thread is stopped while it holds a lock the others need). With
this running, 3 hitches of 55-150 ms in 5 minutes, and the sampler itself
stalled about as long; without it, standing in the same place, none in 4
minutes. Trust only a hitch whose stacks point somewhere specific.
"""
import collections
import os
import re
import subprocess
import sys
import time
import ctypes

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import sampler as S  # noqa: E402

HITCH = re.compile(r"hitch: frame (\d+) interval ([\d.]+) ms")


def opt(args, name, default):
    if name in args:
        i = args.index(name)
        v = args[i + 1]
        del args[i:i + 2]
        return v
    return default


def main():
    args = sys.argv[1:]
    run_dir = os.path.abspath(opt(args, "--dir", os.path.join(ROOT, "work", "run")))
    names = opt(args, "--threads", "Main XThread,F8000128,Native GPU commands").split(",")
    min_ms = float(opt(args, "--min", "40"))
    top = int(opt(args, "--top", "14"))
    pid = int(args[0])
    seconds = float(args[1]) if len(args) > 1 else 120.0

    hproc = S.k32.OpenProcess(S.PROCESS_ALL, False, pid)
    targets = []
    for tid in S.threads_of(pid):
        h = S.k32.OpenThread(S.THREAD_ACCESS, False, tid)
        if not h:
            continue
        desc = ctypes.c_wchar_p()
        if S.k32.GetThreadDescription(h, ctypes.byref(desc)) >= 0 and desc.value:
            label = next((n for n in names if n.lower() in desc.value.lower()), None)
            if label:
                targets.append((label, h))
                continue
        S.k32.CloseHandle(h)
    if not targets:
        sys.exit("none of the threads found")
    print("threads:", ", ".join(t[0] for t in targets), flush=True)

    S.dbghelp.SymSetOptions(0x4)
    S.dbghelp.SymInitialize(hproc, None, True)
    fta = S.FTA(lambda hp, a: S.dbghelp.SymFunctionTableAccess64(hp, a))
    gmb = S.GMB(lambda hp, a: S.dbghelp.SymGetModuleBase64(hp, a))
    raw = ctypes.create_string_buffer(1232 + 16)
    ctx_addr = (ctypes.addressof(raw) + 15) & ~15

    def walk(hthread):
        if S.k32.SuspendThread(hthread) == 0xFFFFFFFF:
            return None
        try:
            ctypes.memset(ctx_addr, 0, 1232)
            ctypes.c_uint32.from_address(ctx_addr + 0x30).value = S.CONTEXT_FULL
            if not S.k32.GetThreadContext(hthread, ctypes.c_void_p(ctx_addr)):
                return None
            rip = ctypes.c_uint64.from_address(ctx_addr + 0xF8).value
            frame = S.STACKFRAME64()
            frame.AddrPC.Offset, frame.AddrPC.Mode = rip, 3
            frame.AddrStack.Offset, frame.AddrStack.Mode = ctypes.c_uint64.from_address(ctx_addr + 0x98).value, 3
            frame.AddrFrame.Offset, frame.AddrFrame.Mode = ctypes.c_uint64.from_address(ctx_addr + 0xA0).value, 3
            pcs = []
            for _ in range(48):
                if not S.dbghelp.StackWalk64(0x8664, hproc, hthread, ctypes.byref(frame), ctypes.c_void_p(ctx_addr),
                                             None, fta, gmb, None):
                    break
                if not frame.AddrPC.Offset:
                    break
                pcs.append(frame.AddrPC.Offset)
            return pcs or [rip]
        finally:
            S.k32.ResumeThread(hthread)

    log = os.path.join(run_dir, "native_gpu.log")
    pos = os.path.getsize(log) if os.path.exists(log) else 0
    ring = collections.deque()
    hitches = []  # (frame, ms, {label: [stacks]})
    end = time.perf_counter() + seconds
    last_poll = 0.0
    while time.perf_counter() < end:
        for label, h in targets:
            t0 = time.perf_counter()
            pcs = walk(h)
            t1 = time.perf_counter()
            if pcs:
                ring.append((t1, label, pcs, (t1 - t0) * 1000.0))
        now = time.perf_counter()
        while ring and ring[0][0] < now - 3.0:
            ring.popleft()
        if now - last_poll >= 0.005:
            last_poll = now
            try:
                size = os.path.getsize(log)
            except OSError:
                size = pos
            if size > pos:
                with open(log, "rb") as f:
                    f.seek(pos)
                    text = f.read(size - pos).decode("utf-8", "replace")
                pos = size
                for m in HITCH.finditer(text):
                    ms = float(m.group(2))
                    if ms < min_ms:
                        continue
                    lo = now - ms / 1000.0 - 0.020
                    per = collections.defaultdict(list)
                    for t, label, pcs, took in ring:
                        if t >= lo:
                            per[label].append((pcs, took))
                    hitches.append((int(m.group(1)), ms, per))
                    print("hitch: frame %s, %.1f ms" % (m.group(1), ms), flush=True)
    if not hitches:
        print("no hitches of %.0f ms or more in %.0f s" % (min_ms, seconds))
        return

    mods = S.modules_of(hproc)

    def locate(a):
        for b, size, name in mods:
            if b <= a < b + size:
                return name, a - b
        return None, a

    uniq = sorted({a for _, _, per in hitches for st in per.values() for s, _ in st for a in s})
    by_mod = collections.defaultdict(list)
    for a in uniq:
        name, off = locate(a)
        by_mod[name].append((a, off))
    names_of = {}
    for mod, items in by_mod.items():
        if not mod or not os.path.exists(os.path.splitext(mod)[0] + ".pdb"):
            for a, off in items:
                names_of[a] = "%s+%#x" % (os.path.basename(mod) if mod else "?", off)
            continue
        inp = "\n".join("%#x" % off for _, off in items) + "\n"
        res = subprocess.run([S.SYMBOLIZER, "--obj=" + mod, "--relative-address", "--no-inlines",
                              "--functions=linkage", "--output-style=GNU"], input=inp, capture_output=True, text=True)
        lines = res.stdout.split("\n")
        for i, (a, off) in enumerate(items):
            fn = lines[2 * i] if 2 * i < len(lines) else "?"
            names_of[a] = fn if fn and fn != "??" else "%s+%#x" % (os.path.basename(mod), off)

    def short(n):
        return n if len(n) <= 90 else n[:87] + "..."

    for frame, ms, per in hitches:
        print("\n=== hitch frame %d, %.1f ms" % (frame, ms))
        for label, _ in targets:
            got = per.get(label, [])
            if not got:
                continue
            st = [s for s, _ in got]
            slow = max(got, key=lambda g: g[1])
            print("--- %s: %d samples, the slowest stack walk %.1f ms, at:" % (label, len(st), slow[1]))
            for a in slow[0][:8]:
                print("      " + short(names_of[a]))
            sig = collections.Counter(tuple(names_of[a] for a in s[:12]) for s in st)
            stack, n = sig.most_common(1)[0]
            print("  most common stack (%d of %d):" % (n, len(st)))
            for fn in stack:
                print("    " + short(fn))
            incl = collections.Counter()
            for s in st:
                for fn in {names_of[a] for a in s}:
                    incl[fn] += 1
            print("  inclusive:")
            for fn, c in incl.most_common(top):
                print("  %5.0f%%  %s" % (100.0 * c / len(st), short(fn)))


if __name__ == "__main__":
    main()
