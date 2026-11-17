"""The game's mask mesh for the mask creator's 3D preview, taken from a running game.

  python mask_mesh.py <pid> [work dir = work\\run]
      -> ArmyOfTwoOpenPortroid\\ao2\\www\\masks\\mask_mesh.js (the mask editor lives there)

Open the Masks menu first (the mask on the character turning on the right).
The script asks the native renderer for a frame trace (capture.trigger in the
game's working directory), finds the mask's draw there (indexed triangles
with three 256x256 DXT textures: diffuse, normal, specular) and reads its
vertex and index buffers from the guest's physical memory (0xA0000000 up).

Vertices are 40 bytes, big-endian: position float3, a pad, packed normal /
tangent / colour (16 bytes), UV float2. UE3's axes (x forward, y up, z across,
left-handed) become the preview's (x across, y up, z forward, right-handed),
centred and scaled to about one unit; triangles are wound to face outward.

The mesh is the game's, so the file is not in git (.gitignore) and deploy
leaves it out: every player makes it from their own game.
"""
import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import struct
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST_BASE = 0x100000000
PHYSICAL = 0xA0000000
STRIDE = 40

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE


def read(h, addr, size):
    buf = (ctypes.c_char * size)()
    got = ctypes.c_size_t(0)
    if not k32.ReadProcessMemory(h, ctypes.c_void_p(HOST_BASE + addr), buf, size, ctypes.byref(got)):
        raise SystemExit(f"cannot read guest {addr:08X} (error {ctypes.get_last_error()})")
    return buf.raw


def find_mask_draw(trace):
    """(vertices address, size, indices address, size, index count) of the biggest matching draw."""
    best = None
    for block in re.split(r"\n(?=draw \d+:)", trace):
        head = re.match(r"draw \d+: prim 4 count (\d+) indexed", block)
        if not head:
            continue
        textures = re.findall(r"ps tex\d fetch \d: base \w+ fmt 18 256x256", block)
        v = re.search(r"vertices ([0-9A-F]{8}) size (\d+)", block)
        i = re.search(r"indices ([0-9A-F]{8}) size (\d+)", block)
        if len(textures) < 3 or not v or not i or int(v.group(2)) % STRIDE:
            continue
        found = (int(v.group(1), 16), int(v.group(2)), int(i.group(1), 16), int(i.group(2)), int(head.group(1)))
        if not best or found[4] > best[4]:
            best = found
    return best


def main():
    pid = int(sys.argv[1])
    work = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "work", "run"))
    trace_path = os.path.join(work, "frame_trace.txt")
    old = os.path.getmtime(trace_path) if os.path.exists(trace_path) else 0
    open(os.path.join(work, "capture.trigger"), "w").close()
    for _ in range(100):
        time.sleep(0.1)
        if os.path.exists(trace_path) and os.path.getmtime(trace_path) > old and \
                not os.path.exists(os.path.join(work, "capture.trigger")):
            break
    time.sleep(0.5)  # the trace is written while the frame draws
    draw = find_mask_draw(open(trace_path, encoding="utf-8", errors="replace").read())
    if not draw:
        raise SystemExit("no mask draw in frame_trace.txt: is the Masks menu open (native renderer on)?")
    vaddr, vsize, iaddr, isize, count = draw

    h = k32.OpenProcess(0x0010 | 0x0400, False, pid)
    if not h:
        raise SystemExit(f"OpenProcess failed: {ctypes.get_last_error()}")
    vb = read(h, PHYSICAL + vaddr, vsize)
    ib = read(h, PHYSICAL + iaddr, isize)
    index = list(struct.unpack(f">{count}H", ib[:count * 2]))

    pos, uv = [], []
    for n in range(vsize // STRIDE):
        o = n * STRIDE
        x, y, z = struct.unpack(">3f", vb[o:o + 12])
        pos.append((z, y, x))  # UE3 -> right-handed, x across, z forward
        uv.append(struct.unpack(">2f", vb[o + 32:o + 40]))
    if max(index) >= len(pos):
        raise SystemExit(f"index {max(index)} past {len(pos)} vertices: not the mask's buffers?")
    lo = [min(p[k] for p in pos) for k in range(3)]
    hi = [max(p[k] for p in pos) for k in range(3)]
    centre = [(lo[k] + hi[k]) / 2 for k in range(3)]
    scale = 2.2 / max(hi[k] - lo[k] for k in range(3))
    pos = [tuple((p[k] - centre[k]) * scale for k in range(3)) for p in pos]

    # Wind every triangle to face away from a point behind the face.
    inside = (0.0, 0.0, -0.9)
    for t in range(0, len(index), 3):
        a, b, c = (pos[index[t + k]] for k in range(3))
        e1 = [b[k] - a[k] for k in range(3)]
        e2 = [c[k] - a[k] for k in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        out = [(a[k] + b[k] + c[k]) / 3 - inside[k] for k in range(3)]
        if sum(n[k] * out[k] for k in range(3)) < 0:
            index[t + 1], index[t + 2] = index[t + 2], index[t + 1]

    mesh = {
        "pos": [round(v, 5) for p in pos for v in p],
        "uv": [round(v, 5) for t in uv for v in t],
        "index": index,
    }
    # The mask editor is in the OpenPortroid repository, next to this one's folder.
    out = os.path.join(os.path.dirname(os.path.dirname(ROOT)), "ArmyOfTwoOpenPortroid", "ao2", "www", "masks",
                       "mask_mesh.js")
    with open(out, "w", encoding="utf-8") as f:
        f.write("// The game's mask mesh, from tools\\mask_mesh.py. Not in git: made from the player's own game.\n")
        f.write("window.MASK_MESH = " + json.dumps(mesh, separators=(",", ":")) + ";\n")
    print(f"{out}: {len(pos)} vertices, {len(index) // 3} triangles")


if __name__ == "__main__":
    main()
