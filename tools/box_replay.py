"""Replays the occlusion boxes of box_replay_<frame>.txt against depth_snap_<frame>.raw.

  python box_replay.py <box_replay_N.txt> [depth_snap_N.raw] [--width 2400 --rows 1440 --pitch 9728]

Both are written by the native renderer with --ao2_native_gpu_occlusion_depth_snap
when a frame's occlusion queries drop to 0 samples. The box vertex shader
(vs 1437540559A8E1E2) is emulated as its disassembly reads:

  box   = floor(index * c254.y)            (c254.y = 1/36)  -> vf1[box]: center xyz, extent xyz
  local = index - 36 * box
  group = floor(local * c254.x)            (c254.x = 1/4)   -> vf2[group]: 4 corner numbers (8_8_8_8)
  corner = that group's component (local - 4 * group)       -> vf0[corner]: unit cube corner
  world = corner * extent + center
  oPos  = the c0..c3 products (with the disassembly's swizzles)

then the host's NDC scale/offset and viewport, rasterized at pixel centres
against the snapshot. For every box: pixels on screen, pixels passing
GEQUAL and LEQUAL against the snapshot (the snapshot is the host depth, after
the host's z mapping), the box's depth range and the snapshot's under it.
"""
import struct
import sys

import numpy as np


def parse(path):
    queries, buffers, cur = [], {}, None
    for line in open(path, encoding="utf-8", errors="replace"):
        t = line.split()
        if not t:
            continue
        if t[0] == "query":
            cur = {"address": t[1], "samples": int(t[3]), "had": int(t[5]), "c": {}, "vf": {}}
            queries.append(cur)
        elif t[0] == "draw" and cur is not None:
            cur["first"] = int(t[t.index("first_vertex") + 1])
            cur["count"] = int(t[t.index("count") + 1])
        elif t[0].startswith("vf") and cur is not None:
            n = int(t[0][2:])
            cur["vf"][n] = {"address": int(t[2], 16), "size": int(t[4]), "stride": int(t[6]), "endian": int(t[8])}
        elif t[0] == "viewport" and cur is not None:
            cur["viewport"] = [float(x) for x in t[1:5]] + [float(t[6]), float(t[7])]
        elif t[0] == "ndc" and cur is not None:
            cur["ndc_scale"] = [float(x) for x in t[2:5]]
            cur["ndc_offset"] = [float(x) for x in t[6:9]]
        elif t[0] == "regs" and cur is not None:
            cur["regs"] = " ".join(t[1:])
        elif t[0].startswith("c") and t[0][1:].isdigit() and cur is not None:
            cur["c"][int(t[0][1:])] = np.array([float(x) for x in t[1:5]])
        elif t[0] == "bytes":
            buffers[int(t[1], 16)] = bytes.fromhex("".join(t[2:]))
    return queries, buffers


def be_words(data, offset, count):
    return struct.unpack(">%dI" % count, data[offset : offset + 4 * count])


def be_floats(data, offset, count):
    return struct.unpack(">%df" % count, data[offset : offset + 4 * count])


def box_vertices(q, buffers):
    c = q["c"]
    # The disassembly's vfN is fetch constant 95 - N (vf0 95: the unit cube,
    # vf1 94: the box records, vf2 93: the corner table).
    vf0, vf1, vf2 = q["vf"][95], q["vf"][94], q["vf"][93]
    b0, b1, b2 = buffers[vf0["address"]], buffers[vf1["address"]], buffers[vf2["address"]]
    out = []
    for i in range(q["count"]):
        x = float(q["first"] + i)  # r0.x: the vertex index
        y = np.float32(c[254][1]) * np.float32(x)
        box = int(np.floor(y))
        center = be_floats(b1, box * vf1["stride"], 3)
        extent = be_floats(b1, box * vf1["stride"] + 12, 3)
        z = np.float32(c[255][2]) * np.float32(np.trunc(y))
        local = np.float32(x) - z
        g = np.float32(c[254][0]) * local
        word = be_words(b2, int(np.floor(g)) * vf2["stride"], 1)[0]
        r3 = [word & 0xFF, (word >> 8) & 0xFF, (word >> 16) & 0xFF, (word >> 24) & 0xFF]
        y2 = np.trunc(g) * np.float32(c[255][3]) + z
        k = np.float32(x) - y2
        rz = r3[0] if k == 0 else r3[1]
        rx = r3[2] if k + c[255][1] == 0 else rz
        rx = r3[3] if k + c[255][0] == 0 else rx
        corner = be_floats(b0, int(rx) * vf0["stride"], 3)
        p = np.array(corner + (1.0,)) * np.array(extent + (1.0,))
        r1 = p[:3] + np.array(center)
        r0 = 1.0 * c[3][[0, 3, 2, 1]]                      # r0.wwww * c3.xwzy (w = 1)
        r0 = r1[2] * c[2][[0, 3, 2, 1]] + r0               # r1.z * c2.xwzy + r0
        r0 = r1[1] * c[1][[0, 2, 1, 3]] + r0[[0, 2, 3, 1]]  # r1.y * c1.xzyw + r0.xzwy
        pos = r1[0] * c[0] + r0[[0, 2, 1, 3]]               # r1.x * c0 + r0.xzyw
        out.append(pos)
    return np.array(out), (center, extent)


def raster(q, clip, depth):
    vx, vy, vw, vh, zmin, zmax = q["viewport"]
    s, o = np.array(q["ndc_scale"]), np.array(q["ndc_offset"])
    pos = clip.copy()
    pos[:, :3] = pos[:, :3] * s + o * pos[:, 3:4]
    w = pos[:, 3]
    if np.any(w <= 0):
        behind = int(np.sum(w <= 0))
    else:
        behind = 0
    ndc = pos[:, :3] / w[:, None]
    sx = vx + (ndc[:, 0] * 0.5 + 0.5) * vw
    sy = vy + (0.5 - ndc[:, 1] * 0.5) * vh
    sz = zmin + ndc[:, 2] * (zmax - zmin)
    H, W = depth.shape
    covered = np.zeros((H, W), bool)
    zbuf_min = np.full((H, W), np.inf)
    zbuf_max = np.full((H, W), -np.inf)
    for t in range(0, len(sx) - 2, 3):
        if np.any(w[t : t + 3] <= 0):
            continue
        x0, y0, x1, y1 = (int(max(0, np.floor(min(sx[t : t + 3])))), int(max(0, np.floor(min(sy[t : t + 3])))),
                          int(min(W - 1, np.ceil(max(sx[t : t + 3])))), int(min(H - 1, np.ceil(max(sy[t : t + 3])))))
        if x0 > x1 or y0 > y1:
            continue
        px, py = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        ax, ay, bx, by, cx, cy = sx[t], sy[t], sx[t + 1], sy[t + 1], sx[t + 2], sy[t + 2]
        area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
        if abs(area) < 1e-9:
            continue
        w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area
        w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        z = w0 * sz[t] + w1 * sz[t + 1] + w2 * sz[t + 2]
        region = (slice(y0, y1 + 1), slice(x0, x1 + 1))
        covered[region] |= inside
        zbuf_min[region] = np.where(inside, np.minimum(zbuf_min[region], z), zbuf_min[region])
        zbuf_max[region] = np.where(inside, np.maximum(zbuf_max[region], z), zbuf_max[region])
    n = int(covered.sum())
    if not n:
        return n, 0, 0, behind, (sx.min(), sx.max(), sy.min(), sy.max(), sz.min(), sz.max()), None
    d = depth[covered]
    geq = int(np.sum(zbuf_max[covered] >= d))
    leq = int(np.sum(zbuf_min[covered] <= d))
    return n, geq, leq, behind, (sx.min(), sx.max(), sy.min(), sy.max(), sz.min(), sz.max()), (d.min(), d.max())


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    opts = dict(zip(sys.argv[1::2], sys.argv[2::2]))
    replay = args[0]
    snap = args[1] if len(args) > 1 else replay.replace("box_replay_", "depth_snap_").replace(".txt", ".raw")
    width, rows, pitch = int(opts.get("--width", 2400)), int(opts.get("--rows", 1440)), int(opts.get("--pitch", 9728))
    raw = np.fromfile(snap, dtype=np.uint8)[: pitch * rows].reshape(rows, pitch)[:, : width * 4]
    depth = raw.copy().view(np.float32).reshape(rows, width).astype(np.float64)
    queries, buffers = parse(replay)
    for q in queries:
        try:
            clip, (center, extent) = box_vertices(q, buffers)
        except (KeyError, struct.error, IndexError) as e:
            print("%s: cannot replay (%s)" % (q["address"], e))
            continue
        vp = q["viewport"]
        n, geq, leq, behind, bounds, drange = raster(q, clip, depth[: int(vp[3]), : int(vp[2])])
        print("%s samples %-7d had %-7d | box %d center %.0f %.0f %.0f extent %.0f %.0f %.0f" % (
            q["address"], q["samples"], q["had"], int((q["first"]) // 36), *center, *extent))
        print("    screen x %.0f..%.0f y %.0f..%.0f z %.5f..%.5f | %d vertices behind the camera" % (*bounds, behind))
        if n:
            print("    covers %d px, GEQUAL passes %d, LEQUAL passes %d | snapshot depth there %.5f..%.5f" % (
                n, geq, leq, *drange))
        else:
            print("    covers no pixel")


if __name__ == "__main__":
    main()
