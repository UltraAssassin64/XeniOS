"""Avatar mesh asset -> OBJ (all submeshes) + MTL + PNG textures + per-vertex skin CSV.
usage: mesh_export.py out_dir file.strb ..."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import mesh_payload
from mesh_obj import decode_all
from mesh_vtx import half, dec3n
from mesh_tex import read_textures, untile, swap16, dxt_decode, write_png

out = sys.argv[1]; os.makedirs(out, exist_ok=True)
for fn in sys.argv[2:]:
    name = os.path.basename(fn)[:-5]
    u = mesh_payload(open(fn, "rb").read())
    H, subs, end = decode_all(u)
    texs, tend = read_textures(u, end, H[6])
    pngs = []
    for k, t in enumerate(texs):
        if t["empty"] or (t["fmt"] & 0xff) not in (0x52, 0x54): pngs.append(None); continue
        lin, bw, bh, bpb = untile(t, swap16(t["data"][0]))
        W, Hh, px = dxt_decode(lin, bw, bh, bpb)
        p = "%s_tex%d.png" % (name, k); write_png(os.path.join(out, p), W, Hh, px); pngs.append(p)
    with open(os.path.join(out, name + ".mtl"), "w") as m:
        for k, p in enumerate(pngs):
            m.write("newmtl tex%d\nKd 1 1 1\n%s\n" % (k, ("map_Kd " + p) if p else "# runtime-filled texture (empty in asset)"))
    base = 0; tot_v = tot_t = 0
    with open(os.path.join(out, name + ".obj"), "w") as f, open(os.path.join(out, name + "_skin.csv"), "w") as sk:
        f.write("# %s - decoded from dash 17559 avatar asset\nmtllib %s.mtl\n" % (name, name))
        sk.write("submesh,vertex,b0,w0,b1,w1,b2,w2,b3,w3\n")
        for si, (s, vh, V, I) in enumerate(subs):
            f.write("o %s_sub%d_fmt%d\nusemtl tex%d\n" % (name, si, s["fmt"], min(si, len(texs) - 1)))
            for v in V: f.write("v %.6f %.6f %.6f\n" % v[0])
            for v in V: f.write("vt %.6f %.6f\n" % (half(v[5][0]), 1.0 - half(v[5][1])))
            for v in V: f.write("vn %.5f %.5f %.5f\n" % dec3n(v[1]))
            for t in range(0, len(I), 3):
                a, b, c = (base + I[t] + 1, base + I[t + 1] + 1, base + I[t + 2] + 1)
                f.write("f %d/%d/%d %d/%d/%d %d/%d/%d\n" % (a, a, a, b, b, b, c, c, c))
            for i, v in enumerate(V):
                ws = [(v[2] >> (8 * k)) & 0xff for k in range(4)]; bs = [(v[3] >> (8 * k)) & 0xff for k in range(4)]
                sk.write("%d,%d,%s\n" % (si, i, ",".join("%d,%.4f" % (bs[k], ws[k] / 255) for k in range(4))))
            base += len(V); tot_v += len(V); tot_t += len(I) // 3
    print("%-28s submeshes=%d verts=%d tris=%d textures=%s" % (name, len(subs), tot_v, tot_t, [p or "runtime" for p in pngs]))
