"""Compare the checksum.log of two co-op machines (--ao2_coop_checksum_log=true).

  python checksum_diff.py [A checksum.log] [B checksum.log]

Without arguments: work\\runA\\checksum.log and work\\runB\\checksum.log.
Prints the first frame whose checksum 1 parts (each PlayerController's
Location / Rotation, coop_checksum.cpp) or the pawns' simulated state differ
(place, and "st": DesiredRotation, RotationRate, Physics, Velocity,
root motion..., c_* the controller's camera), the word that differs as a
float (location) or rotator units (rotation), and the frames before it. The
pawns' state of those frames is printed too, with the r_* values the
renderer writes (they may differ; the simulation must not depend on them)
and c_vt, the camera's view target by name (spawned actors may be numbered
differently on the two machines).
"""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIELDS = ["loc.x", "loc.y", "loc.z", "rot.pitch", "rot.yaw", "rot.roll"]


def parse(path):
    """frame -> list of lines of that frame (a frame may tick more than once),
    for the last lockstep run with the players' pawns in it (the frames restart
    at every level start; the lobby has no pawns)."""
    runs, bad = [], 0
    render = {}  # frame -> pawn -> its whole state (the last run's frames win)
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line.startswith("F "):
                continue
            head, _, parts = line.rstrip("\n").partition(" |")
            words = head.split()
            frame = int(words[1])
            bad += words[-1] == "BAD"
            if not runs or frame < runs[-1]["last"]:
                runs.append({"last": frame, "frames": {}, "pawns": False})
            run = runs[-1]
            run["last"] = frame
            run["pawns"] |= " pawn " in parts
            if not parts.strip():
                # a world tick without the hash (paused): keep a frame's line with controllers
                run["frames"].setdefault(frame, [])
                continue
            frames = run["frames"]
            actors = {}
            for part in parts.split(" ;"):
                w = part.split()
                if not w:
                    continue
                own = [int(x, 16) for x in w[2:5] + w[6:9]]
                pawn = None
                if len(w) >= 19 and w[9] == "pawn":
                    state = dict(t.split("=", 1) for t in w[20:] if "=" in t) if w[19:20] == ["st"] else {}
                    sim = {k: v for k, v in state.items() if not k.startswith("r_") and k != "c_vt"}
                    pawn = (w[10], [int(x, 16) for x in w[12:15] + w[16:19]], sim)
                    render.setdefault(frame, {})[w[10]] = state
                actors[w[0]] = (own, pawn)
            frames.setdefault(frame, []).append((head, actors))
    games = [r for r in runs if r["pawns"]] or runs
    return ({k: v for k, v in games[-1]["frames"].items() if v} if games else {}), bad, render


def show(value, field):
    if field.startswith("loc"):
        return "%08X (%.3f)" % (value, struct.unpack(">f", struct.pack(">I", value))[0])
    return "%08X (%d)" % (value, struct.unpack(">i", struct.pack(">I", value))[0])


def main():
    a_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "work", "runA", "checksum.log")
    b_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "work", "runB", "checksum.log")
    a, a_bad, a_state = parse(a_path)
    b, b_bad, b_state = parse(b_path)
    common = sorted(set(a) & set(b))
    print("A: %d frames, B: %d frames, both: %d (%s..%s); lines not adding up (BAD): A %d, B %d" %
          (len(a), len(b), len(common), common[0] if common else "-", common[-1] if common else "-", a_bad, b_bad))
    for i, frame in enumerate(common):
        la, lb = a[frame][-1], b[frame][-1]
        if la[1] == lb[1]:
            continue
        print("\nfirst difference on frame %d (DESYNC frames are the record's: this + 1)" % frame)
        for back in common[max(0, i - 3):i]:
            print("  %d  A %s\n  %*s  B %s" % (back, a[back][-1][0], len(str(back)), "", b[back][-1][0]))
        print("> %d  A %s\n  %*s  B %s" % (frame, la[0], len(str(frame)), "", lb[0]))
        for name in sorted(set(la[1]) | set(lb[1])):
            if name not in la[1] or name not in lb[1]:
                print("  %s: only on %s" % (name, "A" if name in la[1] else "B"))
                continue
            (own_a, pawn_a), (own_b, pawn_b) = la[1][name], lb[1][name]
            for field, va, vb in zip(FIELDS, own_a, own_b):
                if va != vb:
                    print("  %s %s: A %s  B %s" % (name, field, show(va, field), show(vb, field)))
            if pawn_a and pawn_b:
                for field, va, vb in zip(FIELDS, pawn_a[1], pawn_b[1]):
                    if va != vb:
                        print("    pawn %s %s: A %s  B %s" % (pawn_a[0], field, show(va, field), show(vb, field)))
                for key in sorted(set(pawn_a[2]) | set(pawn_b[2])):
                    if pawn_a[2].get(key) != pawn_b[2].get(key):
                        print("    pawn %s st %s: A %s  B %s" % (pawn_a[0], key, pawn_a[2].get(key), pawn_b[2].get(key)))
        print("\npawn state (* = differs between A and B):")
        for back in common[max(0, i - 5):i + 1]:
            for pawn in sorted(set(a_state.get(back, {})) | set(b_state.get(back, {}))):
                sa, sb = a_state.get(back, {}).get(pawn, {}), b_state.get(back, {}).get(pawn, {})
                cells = ["%s%s=%s%s" % ("*" if sa.get(k) != sb.get(k) else "", k, sa.get(k),
                                        "|" + str(sb.get(k)) if sa.get(k) != sb.get(k) else "")
                         for k in sorted(set(sa) | set(sb))]
                print("  %d %s: %s" % (back, pawn, " ".join(cells)))
        return
    print("no difference in the frames both logged")


if __name__ == "__main__":
    main()
