"""First rand() call that differs between two machines' rand.log
(--ao2_coop_rand_log=true, see port/src/coop_checksum.cpp).

  python rand_diff.py [A.log B.log]     (default: work\\runA\\rand.log, work\\runB\\rand.log)

A log restarts its frames at every level start; the logs are split there
and the parts compared in order. For the first frame whose calls differ it
prints that frame's calls of both side by side (the state before > after,
t = in UWorld::Tick, s = outside; then the return addresses) from the first
difference on. H lines are the weapons' shots with their impacts (what
each trace hit), between the rand() calls; components' numbers (e.g.
SkeletalMeshComponent_84) differ between machines and are not compared.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def parts(path):
    """[ {frame: [(where, states, chain), ...]} ] - one per level start."""
    out, cur, last = [], None, None
    with open(path, encoding="latin-1") as f:
        for line in f:
            p = line.split()
            if len(p) < 3 or p[0] not in ("R", "H") or (p[0] == "R" and len(p) < 5):
                continue
            frame = int(p[1])
            if cur is None or (last is not None and frame < last):
                cur = {}
                out.append(cur)
            last = frame
            if p[0] == "H":  # a shot and its impacts (coop_checksum.cpp)
                # components are numbered as each machine created them; an
                # impact's last word is a byte and 3 bytes of stack garbage
                impacts = [re.sub(r"(\S{2})\S{6}$", r"\1", i) if i.count(" ") >= 19 else i
                           for i in " ".join(p[3:]).removesuffix(" ;").split(" ; ")]
                cur.setdefault(frame, []).append(("H", p[2], re.sub(r"(Component)_\d+", r"\1_#", " ; ".join(impacts))))
            else:
                cur.setdefault(frame, []).append((p[2], p[3], " ".join(p[4:])))
    return out


HEX = re.compile(r"[0-9A-F]{8}$")


def same(x, y):
    """Two calls (or shots) are the same. A word of an impact the log printed
    as an object name on one machine only is a number that happened to be an
    object's address there."""
    if x == y:
        return True
    if x[0] != "H" or y[0] != "H":
        return False
    tx, ty = x[2].split(), y[2].split()
    if len(tx) != len(ty):
        return False
    # after "|": impacts of 20 words and ";" - only HitActor (word 0) and
    # HitComponent (word 18) are object names for sure
    start = tx.index("|") + 1 if "|" in tx else len(tx)
    for i, (u, v) in enumerate(zip(tx, ty)):
        if u == v:
            continue
        word = (i - start) % 21 if i >= start else -1
        if word in (-1, 0, 18) or (HEX.match(u) and HEX.match(v)):
            return False
    return True


def main():
    a_path, b_path = (sys.argv[1:3] if len(sys.argv) >= 3 else
                      [os.path.join(ROOT, "work", "run" + n, "rand.log") for n in "AB"])
    pa, pb = parts(a_path), parts(b_path)
    print("A: %d part(s), B: %d part(s)" % (len(pa), len(pb)))
    for i, (a, b) in enumerate(zip(pa, pb)):
        frames = sorted(set(a) & set(b))
        print("part %d: frames %s..%s in both, A %d / B %d calls" % (
            i, frames[0] if frames else "-", frames[-1] if frames else "-",
            sum(len(v) for v in a.values()), sum(len(v) for v in b.values())))
        for frame in frames:
            ca, cb = a[frame], b[frame]
            if len(ca) == len(cb) and all(same(x, y) for x, y in zip(ca, cb)):
                continue
            k = next((j for j, (x, y) in enumerate(zip(ca, cb)) if not same(x, y)), min(len(ca), len(cb)))
            print("\nfirst difference: part %d, frame %d, call %d (A %d calls, B %d)" % (i, frame, k, len(ca), len(cb)))
            for j in range(max(0, k - 3), max(len(ca), len(cb))):
                mark = ">" if j >= k else " "
                for name, calls in (("A", ca), ("B", cb)):
                    c = calls[j] if j < len(calls) else None
                    print("%s %3d %s %s" % (mark, j, name, "%s %s %s" % c if c else "-"))
                if j > k + 20:
                    print("  ...")
                    break
            return
    print("no difference")


main()
