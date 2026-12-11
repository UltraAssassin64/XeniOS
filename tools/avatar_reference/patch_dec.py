"""Type-4 'patch' blocks (face shapes, clothing hiding templates).
Block = sequence of entries. Entry (0x20 bytes): u32 count, u32 target buffer size (identifies index vs vertex buffer
of the target asset), 8-byte target selector, 8-byte namespace, u32 0, u32 W, then bit data:
  index entry  -> count x W-bit sorted triangle ids to hide (W=12 for bodies)
  vertex entry -> a 0x37-byte vertex header whose count slot holds W, then count x (W-bit field + vertex)."""
import sys, os, struct, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import BitBuf
from mesh_vtx import K, f32

def parse_vertex_patch(x, o, order):
    n, size = struct.unpack_from("<II", x, o); wi = struct.unpack_from("<I", x, o + 0x1c)[0]
    h = BitBuf(x[o + 0x1c:]); tol = f32(h.get(0x20, 32)); base = [f32(h.get(0x40 + 32 * k, 32)) for k in range(3)]
    wp = [h.get(0xa0 + 6 * k, 6) for k in range(3)]
    B = [h.get(q, 32) for q in (0xb2, 0xf2, 0x132, 0x172)]; W = [h.get(q, 32) for q in (0xd2, 0x112, 0x152, 0x192)]
    st = [tol * k for k in K]; p = 0x1b2; out = []
    for j in range(n):
        rec = {}
        for f in order:
            if f == "I": rec["I"] = h.get(p, wi); p += wi
            elif f == "P":
                qx = h.get(p, wp[0]); qy = h.get(p + wp[0], wp[1]); qz = h.get(p + wp[0] + wp[1], wp[2]); p += sum(wp)
                y = base[1] + qy * st[1]; z = base[2] + qz * st[2] + (st[2] / 3 if qy & 1 else 0); xx = base[0] + qx * st[0] + (st[0] / 2 if (qy ^ qz) & 1 else 0)
                rec["P"] = (xx, y, z)
            else:
                k = "NWBC".index(f); rec[f] = (h.get(p, W[k]) + B[k]) & 0xffffffff; p += W[k]
        out.append(rec)
    end = o + 0x1c + (n * (sum(wp) + sum(W) + wi) + 0x1b9) // 8
    return dict(count=n, size=size, width=wi, verts=out, end=end)

def parse_patch(x, order="IPNWBC"):
    o = 0; entries = []
    while o + 0x20 <= len(x):
        n, size = struct.unpack_from("<II", x, o); w = struct.unpack_from("<I", x, o + 0x1c)[0]
        if x[o + 0x10:o + 0x18] != bytes.fromhex("c1c8f109a19cb2e0"): break
        if n and x[o + 0x20:o + 0x24] == b"\x02\x44\xed\x36":      # vertex entry: header tol follows
            e = parse_vertex_patch(x, o, order); e["kind"] = "vertex"; entries.append(e); o = e["end"]
        else:
            h = BitBuf(x[o + 0x20:]); vals = [h.get(k * w, w) for k in range(n)] if w else []
            entries.append(dict(kind="index", count=n, size=size, width=w, values=vals)); o = o + 0x20 + (n * w + 7) // 8
    return entries, o
