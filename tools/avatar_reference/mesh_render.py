"""Quick orthographic flat-shaded render of decoded meshes (front view) to PNG, for sanity checking."""
import sys, os, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import mesh_payload
from mesh_obj import decode_all
from mesh_tex import write_png
S = 320
out = sys.argv[1]
for fn in sys.argv[2:]:
    u = mesh_payload(open(fn, "rb").read()); H, subs, iend = decode_all(u)
    P = []; I = []
    for s, vh, V, II in subs: I += [len(P) + i for i in II]; P += [v[0] for v in V]
    xs = [p[0] for p in P]; ys = [p[1] for p in P]
    cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
    sc = (S - 20) / max(max(xs) - min(xs), max(ys) - min(ys))
    zb = [[-1e9] * S for _ in range(S)]; img = [[(30, 30, 40, 255)] * S for _ in range(S)]
    L = (0.3, 0.5, 0.8); ln = math.sqrt(sum(c * c for c in L)); L = tuple(c / ln for c in L)
    for t in range(0, len(I), 3):
        a, b, c = P[I[t]], P[I[t + 1]], P[I[t + 2]]
        n = ((b[1]-a[1])*(c[2]-a[2]) - (b[2]-a[2])*(c[1]-a[1]), (b[2]-a[2])*(c[0]-a[0]) - (b[0]-a[0])*(c[2]-a[2]), (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0]))
        nl = math.sqrt(sum(k * k for k in n)) or 1
        sh = abs(sum(n[k] / nl * L[k] for k in range(3)))
        col = (int(60 + 180 * sh), int(60 + 160 * sh), int(60 + 140 * sh), 255)
        pts = [((p[0] - cx) * sc + S / 2, S / 2 - (p[1] - cy) * sc, p[2]) for p in (a, b, c)]
        x0, x1 = max(0, int(min(p[0] for p in pts))), min(S - 1, int(max(p[0] for p in pts)) + 1)
        y0, y1 = max(0, int(min(p[1] for p in pts))), min(S - 1, int(max(p[1] for p in pts)) + 1)
        (ax, ay, az), (bx, by, bz), (qx, qy, qz) = pts
        den = (by - qy) * (ax - qx) + (qx - bx) * (ay - qy)
        if abs(den) < 1e-12: continue
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                w0 = ((by - qy) * (x - qx) + (qx - bx) * (y - qy)) / den
                w1 = ((qy - ay) * (x - qx) + (ax - qx) * (y - qy)) / den
                w2 = 1 - w0 - w1
                if w0 < 0 or w1 < 0 or w2 < 0: continue
                z = w0 * az + w1 * bz + w2 * qz
                if z > zb[y][x]: zb[y][x] = z; img[y][x] = col
    name = os.path.basename(fn)[:-5]
    write_png(os.path.join(out, name + "_front.png"), S, S, img)
    print("rendered", name)
