"""What a level wants from the player, read from the running game (for writing routes).

  python levelmap.py [--dir work\\run] [RADIUS]

Prints the player's place, then within RADIUS (default: all) of it, nearest first:
context actions (AO2SeqEvent_CSAUsed: the trigger, its place, the request, whether it
is on and how often it went off - a route's "x y z use TRIGGER REQUEST"), things to
shoot (SeqEvent_TakeDamage on a StaticMeshActor: "x y z shoot X Y Z"), the level's
GPS path by group (the designers' own route, the blue line on screen), and the
level's living pawns by kind.
"""
import os
import struct
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
from ue3probe import Mem, objects  # noqa: E402


def main():
    args = sys.argv[1:]
    run_dir = os.path.join(ROOT, "work", "run")
    if "--dir" in args:
        i = args.index("--dir")
        run_dir = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    radius = float(args[0]) if args else float("inf")
    m = Mem(int(open(os.path.join(run_dir, "game.pid")).read()))

    def place(o):
        raw = m.read(o + 240, 12)
        return struct.unpack(">3f", raw) if raw else None

    engine = m.u32(0x837B7DF4)
    controller = m.u32(m.u32(m.u32(engine + 820)) + 64)
    pawn = m.u32(controller + 528)
    here = place(pawn)
    print("player %s at %.0f %.0f %.0f" % (m.oname(pawn), *here))

    def dist(p):
        return ((p[0] - here[0]) ** 2 + (p[1] - here[1]) ** 2) ** 0.5

    actions, shots = [], []
    objs = objects(m)
    for o in objs:
        cls = m.oname(m.u32(o + 52))
        if cls not in ("AO2SeqEvent_CSAUsed", "SeqEvent_TakeDamage"):
            continue
        path = m.path(o) or ""
        if "Main_Sequence" not in path:
            continue
        orig = m.u32(o + 200)
        p = place(orig) if orig else None
        if not p or dist(p) > radius:
            continue
        flags = m.u32(o + 236) or 0
        if cls == "AO2SeqEvent_CSAUsed":
            req = m.u32(o + 308)
            actions.append((dist(p), "%6.0f  (%.0f %.0f %.0f) use %s %s on=%d went=%d  %s" % (
                dist(p), *p, m.oname(orig), req and m.name(m.u32(req + 60)), flags >> 31 & 1, m.u32(o + 224) or 0,
                path.split("Main_Sequence.")[-1])))
        elif m.oname(m.u32(orig + 52)) == "StaticMeshActor":
            shots.append((dist(p), "%6.0f  shoot %.0f %.0f %.0f  %s on=%d went=%d" % (
                dist(p), *p, m.oname(orig), flags >> 31 & 1, m.u32(o + 224) or 0)))
    print("--- context actions")
    for _, line in sorted(actions):
        print(line)
    print("--- things to shoot")
    for _, line in sorted(shots):
        print(line)
    print("--- GPS path, the level's own route (AO2Waypoint.WaypointPaths): group, then each point and where it leads")
    groups = {}
    for o in objs:
        if m.oname(m.u32(o + 52)) != "AO2Waypoint" or m.oname(o).startswith("Default__"):
            continue
        data, n = m.u32(o + 528), m.u32(o + 532)
        for i in range(n):
            path = data + i * 24
            names = [m.name(m.u32(m.u32(path) + j * 8)) for j in range(m.u32(path + 4))]
            nexts = [m.u32(m.u32(path + 12) + j * 4) for j in range(m.u32(path + 16))]
            for g in names:
                groups.setdefault(g, []).append((o, nexts))
    for g, rows in sorted(groups.items()):
        print(g)
        pointed = {x for _, nexts in rows for x in nexts}
        for o, nexts in sorted(rows, key=lambda r: r[0] in pointed):
            print("  %-16s %.0f %.0f %.0f -> %s" % (
                m.oname(o), *place(o), ", ".join(m.oname(x) for x in nexts)))
    active = m.u32(controller + 3284)
    print("active:", [m.name(m.u32(m.u32(active + 548) + j * 8)) for j in range(m.u32(active + 552))])
    print("--- pawns")
    p = m.u32(m.u32(pawn + 152) + 928)
    n = 0
    while p and n < 256:
        n += 1
        c = m.u32(p + 540)
        hp = struct.unpack(">i", m.read(p + 772, 4))[0]
        if c and hp > 0:
            print("%6.0f  (%.0f %.0f %.0f) %s %d health, %s, enemy %s" % (
                dist(place(p)), *place(p), m.oname(p), hp, m.oname(c), m.u32(c + 712) and m.oname(m.u32(c + 712))))
        p = m.u32(p + 544)


if __name__ == "__main__":
    main()
