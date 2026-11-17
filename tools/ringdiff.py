"""What the blink frame of a ring dump drew differently from both neighbours.

  python ringdiff.py BEFORE BLINK AFTER [--keep-consts]   (frame numbers, run in ring_dump)

Lines are compared without their index (and without the constant hashes
unless --keep-consts); a line of the blink frame that neither neighbour has,
or a line both neighbours have that the blink frame lacks, is printed.
"""
import difflib
import re
import sys

keep = "--keep-consts" in sys.argv
nums = [a for a in sys.argv[1:] if not a.startswith("--")]


def load(n):
    out = []
    for line in open("frame_%s.txt" % n, encoding="utf-8", errors="replace").read().splitlines()[1:]:
        if line.startswith(" "):  # a draw's constant values
            continue
        idx, _, rest = line.partition(" ")
        if not keep:
            rest = re.sub(r"consts vs \w+ ps \w+", "consts", rest)
        out.append((idx, rest))
    return out


a, b, c = (load(n) for n in nums)


def missing(x, y):
    """Lines of y (index, text) that x does not match."""
    sm = difflib.SequenceMatcher(None, [t for _, t in x], [t for _, t in y], autojunk=False)
    got = set()
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag != "equal":
            got.update(range(j1, j2))
    return got


extra = missing(a, b) & missing(c, b)
print("in %s only (%d):" % (nums[1], len(extra)))
for j in sorted(extra):
    print("  %s %s" % b[j])
lost_a = missing(b, a)
lost_c = {c[j][1] for j in missing(b, c)}
lost = [a[j] for j in sorted(lost_a) if a[j][1] in lost_c]
print("in both neighbours, not in %s (%d):" % (nums[1], len(lost)))
for idx, t in lost:
    print("  %s %s" % (idx, t))
