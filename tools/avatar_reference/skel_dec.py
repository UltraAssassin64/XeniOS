"""Built-in avatar skeletons in dash.xex (PTR_DAT_9295a68c -> 2 blobs of 538 bytes; reader FUN_927629f0).
Bit-packed (LSB-first): u32 bone count, channel T @0x20 and channel R @0xB2 (146 bits each: f32 tol, f32 base xyz, u6 widths),
then from bit 0x144 per bone: u8 parent, T(x,y,z), R(x,y,z) (HCP lattice; R is a quaternion log vector)."""
import sys, os, math, struct, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import BitBuf
K = (2.0, 2.0 * math.sqrt(6.0) / 3.0, math.sqrt(3.0))
f32 = lambda u: struct.unpack("<f", struct.pack("<I", u))[0]
def chan(h, o):
    return dict(tol=f32(h.get(o, 32)), base=[f32(h.get(o + 32 * (i + 1), 32)) for i in range(3)], w=[h.get(o + 0x80 + 6 * i, 6) for i in range(3)])
def deq(c, q):
    s = [c["tol"] * k for k in K]; qx, qy, qz = q; b = c["base"]
    y = b[1] + qy * s[1]; z = b[2] + qz * s[2] + (s[2] / 3 if qy & 1 else 0); x = b[0] + qx * s[0] + (s[0] / 2 if (qy ^ qz) & 1 else 0)
    return (x, y, z)
def qexp(v):
    a = math.sqrt(sum(c * c for c in v))
    if a < 1e-12: return (0.0, 0.0, 0.0, 1.0)
    k = math.sin(a) / a; return (v[0] * k, v[1] * k, v[2] * k, math.cos(a))
def qmul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return (aw*bx + ax*bw + ay*bz - az*by, aw*by - ax*bz + ay*bw + az*bx, aw*bz + ax*by - ay*bx + az*bw, aw*bw - ax*bx - ay*by - az*bz)
def qrot(q, v):
    p = qmul(qmul(q, (v[0], v[1], v[2], 0.0)), (-q[0], -q[1], -q[2], q[3])); return p[:3]
def decode(b):
    h = BitBuf(b); n = h.get(0, 32); T = chan(h, 0x20); R = chan(h, 0xb2)
    p = 0x144; bones = []
    for i in range(n):
        par = h.get(p, 8); p += 8
        t = []; 
        for w in T["w"]: t.append(h.get(p, w)); p += w
        r = []
        for w in R["w"]: r.append(h.get(p, w)); p += w
        bones.append(dict(parent=par if par != 0xff else -1, t=deq(T, t), rlog=deq(R, r)))
    return n, T, R, bones, p
def world(bones):   # T is already the model-space bind position (T-pose); rotations are identity
    return [(bn["t"], qexp(bn["rlog"])) for bn in bones]
def world_chain(bones):
    W = []
    for i, bn in enumerate(bones):
        q = qexp(bn["rlog"])
        if bn["parent"] < 0: W.append((bn["t"], q))
        else:
            pt, pq = W[bn["parent"]]; W.append((tuple(a + c for a, c in zip(pt, qrot(pq, bn["t"]))), qmul(pq, q)))
    return W
if __name__ == "__main__":
    for fn in sys.argv[1:]:
        b = open(fn, "rb").read(); n, T, R, bones, end = decode(b)
        print("==", os.path.basename(fn), "bones", n, "T", T, "R", R, "end bit", end, "of", len(b) * 8)
        W = world(bones)
        for i, (bn, w) in enumerate(zip(bones, W)):
            print("%2d parent=%3d local_t=(%7.4f %7.4f %7.4f) |rlog|=%.3f world=(%7.4f %7.4f %7.4f)" % (i, bn["parent"], *bn["t"], math.sqrt(sum(c*c for c in bn["rlog"])), *w[0]))
        json.dump([dict(i=i, parent=bn["parent"], local_t=bn["t"], local_rlog=bn["rlog"], world_pos=w[0]) for i, (bn, w) in enumerate(zip(bones, W))],
                  open(fn[:-4] + ".json", "w"), indent=1)
