import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table
b = open(sys.argv[1], "rb").read()
ch, _ = table(b); p0 = (0x78 + 54 * 73) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
tot = sum(sum(c["w"]) for c in ch)
big = int.from_bytes(b, "little")
def get(p, n): return (big >> p) & ((1 << n) - 1)
def smooth_at(off, w, nf=24):
    m = 1 << w
    v = [get(p0 + f * tot + off, w) for f in range(nf)]
    return sum(min(abs(v[i+1]-v[i]), m-abs(v[i+1]-v[i])) for i in range(nf-1)) / m / (nf-1)
order = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
off = 0; rows = []
for ci, a in order:
    w = ch[ci]["w"][a]
    s_here = smooth_at(off, w)
    best = min(range(tot - w), key=lambda o: smooth_at(o, w, 16))
    rows.append((ch[ci]["bone"], a, w, off, round(s_here, 3), best, round(smooth_at(best, w), 3)))
    off += w
for r in rows[:40]: print("bone %2d ax%d w%2d assumed_off %4d s=%.3f | best_off %4d s=%.3f" % r)
