"""Assemble M's avatar (manifest items) on the dash skeleton and pose it with the Wave clip.
usage: avatar_build.py toc out_dir"""
import sys, os, json, csv, math, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
from strb_blocks import walk
from mesh_dec import mesh_payload
from mesh_obj import decode_all
from mesh_tex import write_png
from skel_dec import qmul, qrot

ITEMS = ["MaleBody", "Head", "Swept from Left", "High Top Sneakers", "Male Suit and Tie", "Leather Biker Gloves"]
d, v, c, l, R = parse(sys.argv[1]); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
here = os.path.dirname(os.path.abspath(__file__))
sk = json.load(open(os.path.join(here, "skel_920f97a8.json")))
parts = []
for nm in ITEMS:
    i = next(r["index"] for r in R if r["name"] == nm)
    nx = R[i + 1]; b = d[nx["strb_off"]:nx["strb_off"] + nx["size"]]
    if 3 not in [t for p, t, sz, cn, da in walk(b, False)]: print("no mesh:", nm); continue
    H, subs, end = decode_all(mesh_payload(b))
    for s, vh, V, I in subs: parts.append((nm, V, I))
    print("%-22s submeshes=%d verts=%d" % (nm, len(subs), sum(len(x[2]) for x in subs)))

frames = {}
for r in csv.DictReader(open(os.path.join(here, "wave_true_frames.csv"))):
    frames.setdefault(int(r["frame"]), {})[int(r["bone"])] = ([float(r[k]) for k in ("tx", "ty", "tz")], [float(r[k]) for k in ("qx", "qy", "qz", "qw")])

def pose(fr):
    W = []
    for bn in sk:
        i, p = bn["i"], bn["parent"]
        t, q = frames[fr][i] if fr is not None else ([0, 0, 0], [0, 0, 0, 1])
        off = [bn["world_pos"][k] - (sk[p]["world_pos"][k] if p >= 0 else 0) + t[k] for k in range(3)]
        if p < 0: W.append((off, tuple(q)))
        else:
            pp, pq = W[p]; W.append(([pp[k] + c for k, c in enumerate(qrot(pq, off))], qmul(pq, tuple(q))))
    return W

def skin(V, W):
    res = []
    for v in V:
        acc = [0.0, 0.0, 0.0]
        for k in range(4):
            w = ((v[2] >> (8 * k)) & 0xff) / 255.0
            if not w: continue
            b = (v[3] >> (8 * k)) & 0xff
            rel = [v[0][m] - sk[b]["world_pos"][m] for m in range(3)]
            p = qrot(W[b][1], rel)
            for m in range(3): acc[m] += w * (W[b][0][m] + p[m])
        res.append(acc)
    return res

def write_obj(fn, W):
    base = 0
    with open(fn, "w") as f:
        for nm, V, I in parts:
            P = skin(V, W) if W else [v[0] for v in V]
            f.write("o %s\n" % re.sub(r"\W+", "_", nm))
            for p in P: f.write("v %.6f %.6f %.6f\n" % tuple(p))
            for t in range(0, len(I), 3): f.write("f %d %d %d\n" % (base + I[t] + 1, base + I[t + 1] + 1, base + I[t + 2] + 1))
            base += len(V)

COL = {"MaleBody": (230, 190, 160), "Head": (230, 190, 160), "Swept from Left": (90, 60, 40), "High Top Sneakers": (220, 220, 220),
       "Male Suit and Tie": (60, 70, 100), "Leather Biker Gloves": (40, 40, 40)}
def render(fn, W, S=360):
    zb = [[-1e9] * S for _ in range(S)]; img = [[(235, 235, 240, 255)] * S for _ in range(S)]
    sc = S / 2.0; cx, cy = 0.0, 0.82
    L = (0.3, 0.5, 0.8); ln = math.sqrt(sum(c * c for c in L)); L = [c / ln for c in L]
    for nm, V, I in parts:
        P = skin(V, W) if W else [v[0] for v in V]; base = COL[nm]
        for t in range(0, len(I), 3):
            a, b, c = P[I[t]], P[I[t + 1]], P[I[t + 2]]
            n = ((b[1]-a[1])*(c[2]-a[2]) - (b[2]-a[2])*(c[1]-a[1]), (b[2]-a[2])*(c[0]-a[0]) - (b[0]-a[0])*(c[2]-a[2]), (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0]))
            nl = math.sqrt(sum(k * k for k in n)) or 1; sh = 0.35 + 0.65 * abs(sum(n[k] / nl * L[k] for k in range(3)))
            col = tuple(int(ch * sh) for ch in base) + (255,)
            pts = [((p[0] - cx) * sc + S / 2, S / 2 - (p[1] - cy) * sc, p[2]) for p in (a, b, c)]
            (ax, ay, az), (bx, by, bz), (qx, qy, qz) = pts
            den = (by - qy) * (ax - qx) + (qx - bx) * (ay - qy)
            if abs(den) < 1e-12: continue
            for y in range(max(0, int(min(ay, by, qy))), min(S - 1, int(max(ay, by, qy)) + 1) + 1):
                for x in range(max(0, int(min(ax, bx, qx))), min(S - 1, int(max(ax, bx, qx)) + 1) + 1):
                    w0 = ((by - qy) * (x - qx) + (qx - bx) * (y - qy)) / den; w1 = ((qy - ay) * (x - qx) + (ax - qx) * (y - qy)) / den; w2 = 1 - w0 - w1
                    if w0 < 0 or w1 < 0 or w2 < 0: continue
                    z = w0 * az + w1 * bz + w2 * qz
                    if z > zb[y][x]: zb[y][x] = z; img[y][x] = col
    write_png(fn, S, S, img)

write_obj(os.path.join(out, "avatar_bindpose.obj"), None)
W0 = pose(0); write_obj(os.path.join(out, "avatar_wave_f0.obj"), W0)
render(os.path.join(out, "avatar_bindpose.png"), None)
nf = len(frames)
for k, fr in enumerate(range(0, nf, max(1, nf // 6))):
    render(os.path.join(out, "avatar_wave_%02d.png" % fr), pose(fr)); print("rendered frame", fr)
