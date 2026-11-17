"""A first route from a level's GPS path: the designers' waypoints from one checkpoint's start towards the next's.

  python tools/gpsroute.py MAP_OF_CP MAP_OF_NEXT [--write tools/routes/CP.path]

MAP_* are saved outputs of levelmap.py run right after loading the checkpoint.
The route ends at the next checkpoint's start. Enabled context actions near the
way are listed in comments: which of them the level wants is for a person (or a
failed run) to say.
"""
import math
import re
import sys
from collections import deque

SKIP = ("RiotShield", "Flip", "SearchSupplyCrate")


def read_map(path):
    groups, actions, group, player, active = {}, [], None, None, []
    for line in open(path, encoding="utf-8", errors="replace"):
        m = re.match(r"player \S+ at (-?\d+) (-?\d+) (-?\d+)", line)
        if m:
            player = tuple(map(int, m.groups()))
        m = re.match(r"\s+\d+\s+\((-?\d+) (-?\d+) (-?\d+)\) use (\S+) (\S+) on=(\d)", line)
        if m:
            actions.append((tuple(map(int, m.groups()[:3])), m.group(4), m.group(5), m.group(6) == "1"))
            continue
        if line.startswith("active:"):
            active = re.findall(r"'([^']+)'", line)
            group = None
        elif re.match(r"\S+$", line) and not line.startswith("---"):
            group = line.strip()
            groups[group] = {}
        elif group:
            m = re.match(r"\s+(\S+)\s+(-?\d+) (-?\d+) (-?\d+) -> ?(.*)", line)
            if m:
                node = groups[group].setdefault(m.group(1), {"at": tuple(map(int, m.groups()[1:4])), "next": []})
                node["next"] += [n.strip() for n in m.group(5).split(",") if n.strip() and n.strip() != "?"]
    return player, groups, actions, active


def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def best_path(graph, start, goal):
    """From the node nearest start, the way to the reachable node nearest goal."""
    first = min(graph, key=lambda n: dist(graph[n]["at"], start) + abs(graph[n]["at"][2] - start[2]))
    came = {first: None}
    queue = deque([first])
    while queue:
        node = queue.popleft()
        for other in graph[node]["next"]:
            if other in graph and other not in came:
                came[other] = node
                queue.append(other)
    last = min(came, key=lambda n: dist(graph[n]["at"], goal) + abs(graph[n]["at"][2] - goal[2]))
    path = []
    while last:
        path.append(graph[last]["at"])
        last = came[last]
    return path[::-1]


def main():
    args = sys.argv[1:]
    out = None
    if "--write" in args:
        i = args.index("--write")
        out = args[i + 1]
        del args[i:i + 2]
    start, groups, actions, active = read_map(args[0])
    goal = read_map(args[1])[0]
    best = []
    for name in sorted(groups, key=lambda g: g not in active):
        if groups[name]:
            path = best_path(groups[name], start, goal)
            score = dist(path[-1], goal) + dist(path[0], start) * 0.2
            if not best or score < best[0] - 1:
                best = [score, name, path]
    _, name, path = best
    lines = ["# from %s (%d %d %d) to %s, GPS group %s, %d from the goal" %
             (args[0][-10:-4], *start, args[1][-10:-4], name, dist(path[-1], goal))]
    for action, actor, request, on in actions:
        if on and request not in SKIP and min(dist(action, p) for p in path + [start]) < 90:
            lines.append("# near: %d %d %d use %s %s" % (*action, actor, request))
    # A waypoint already past (behind the start, near it) would turn the player round.
    points = [p for p in path if dist(p, start) > 40] + [goal]
    lines += ["%d %d %d" % p for p in [start] + points]
    text = "\n".join(lines) + "\n"
    if out:
        with open(out, "w") as f:
            f.write(text)
    print(text)


if __name__ == "__main__":
    main()
