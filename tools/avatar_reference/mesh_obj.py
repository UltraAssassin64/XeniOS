"""Avatar mesh -> OBJ.  usage: mesh_obj.py out_dir file.strb ..."""
import sys, os, struct, math, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import BitBuf, mesh_payload, parse
from mesh_vtx import read_vertices, half, dec3n

def read_indices(u, pos):
    h = BitBuf(u[pos:pos + 8])
    n = h.get(0, 32); bias = h.get(0x20, 16); w = h.get(0x30, 16)
    d = BitBuf(u[pos + 8:])
    idx = [d.get(i * w, w) + bias for i in range(n)]
    end = pos + (n * w + 0x47) // 8
    return idx, end, w, bias

def decode_all(u):
    """All submeshes: [0x21 header + elems][vertex block][index block] each, then the texture records."""
    from mesh_dec import Reader, BitBuf as BB
    hb = BB(u[:0x30]); H = [hb.get(i * 32, 32) for i in range(12)]
    pos = 0x30; out = []
    for k in range(H[5]):
        sb = BB(u[pos:pos + 0x21])
        s = dict(id=sb.get(0, 32), nelem=sb.get(0x20, 5), tris=sb.get(0x25, 32), verts=sb.get(0x45, 32),
                 fmt=sb.get(0x65, 32), stride=sb.get(0x85, 32))
        els = []
        for e in range(s["nelem"]):
            eb = BB(u[pos + 0x21 + 0x18 * e:pos + 0x21 + 0x18 * (e + 1)]); t = eb.get(0, 32)
            # type 3: shader constant (id, float4); type 1: sampler binding (sampler id, texture index, texture index, address mode)
            els.append((t, eb.get(32, 32), eb.get(64, 16), eb.get(80, 16), eb.get(96, 32)) if t == 1 else
                       (t, eb.get(32, 32), *[struct.unpack("<f", struct.pack("<I", eb.get(64 + 32 * j, 32)))[0] for j in range(4)]))
        s["elems"] = els
        pos += 0x21 + 0x18 * s["nelem"]
        vh, V, pos = read_vertices(u, pos, s["fmt"])
        I, pos, w, bias = read_indices(u, pos)
        assert len(V) == s["verts"] and len(I) == 3 * s["tris"], (k, s, len(V), len(I))
        out.append((s, vh, V, I))
    return H, out, pos

def decode_mesh(u):          # first submesh only (kept for older scripts)
    H, subs, end = decode_all(u)
    s, vh, V, I = subs[0]
    return H, s, vh, V, I, end

if __name__ == "__main__":
    out = sys.argv[1]; os.makedirs(out, exist_ok=True)
    for fn in sys.argv[2:]:
        b = open(fn, "rb").read(); u = mesh_payload(b)
        H, s, vh, V, I, iend = decode_mesh(u)
        name = os.path.basename(fn)[:-5]
        assert len(I) == s["tris"] * 3
        bad = sum(1 for i in I if i >= len(V))
        degenerate = sum(1 for t in range(0, len(I), 3) if len({I[t], I[t+1], I[t+2]}) < 3)
        with open(os.path.join(out, name + ".obj"), "w") as f:
            f.write("# %s  verts=%d tris=%d  (decoded from dash 17559 avatar asset)\n" % (name, len(V), len(I) // 3))
            for v in V: f.write("v %.6f %.6f %.6f\n" % v[0])
            for v in V: f.write("vt %.6f %.6f\n" % (half(v[5][0]), 1.0 - half(v[5][1])))
            for v in V: f.write("vn %.5f %.5f %.5f\n" % dec3n(v[1]))
            for t in range(0, len(I), 3):
                a, b2, c = (I[t] + 1, I[t+1] + 1, I[t+2] + 1)
                f.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (a, a, a, b2, b2, b2, c, c, c))
        bones = sorted({(v[3] >> (8 * k)) & 0xff for v in V for k in range(4) if (v[2] >> (8 * k)) & 0xff})
        wsum = {sum((v[2] >> (8 * k)) & 0xff for k in range(4)) for v in V}
        print("%-26s verts=%5d tris=%5d idx_bits=%d out_of_range=%d degenerate=%d  weight sums=%s  bones used=%s" % (
            name, len(V), len(I) // 3, read_indices(u, read_vertices(u, s["data_at"], s["fmt"])[2])[2], bad, degenerate,
            sorted(wsum)[:4], bones))
        print("   after indices @%x of %x: %s" % (iend, len(u), u[iend:iend + 40].hex(" ")))
