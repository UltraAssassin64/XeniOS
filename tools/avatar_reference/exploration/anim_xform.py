import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table, reader
b = open(sys.argv[1], "rb").read()
ch, _ = table(b); p0 = (0x78 + 54 * 73) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
order = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
read, st = reader(b, p0)
q = {k: [] for k in order}
for f in range(frames):
    for k in order: q[k].append(read(ch[k[0]]["w"][k[1]]))
def rev(v, w): return int(format(v, "0%db" % w)[::-1], 2)
def gray(v):
    m = v >> 1
    while m: v ^= m; m >>= 1
    return v
def zz(v, w): return (v >> 1) ^ (-(v & 1))
X = {"raw": lambda v, w: v, "rev": rev, "gray": lambda v, w: gray(v), "zigzag": zz,
     "delta_cum": None}
def step(v, w):
    m = 1 << w
    return sum(min(abs(v[i+1]-v[i]) % m, m-abs(v[i+1]-v[i]) % m) for i in range(len(v)-1)) / m / (len(v)-1)
res = {}
for k, v in q.items():
    w = ch[k[0]]["w"][k[1]]
    sc = {}
    for n, f in X.items():
        if f is None:
            acc = []; s = 0
            for x in v: s = (s + x) % (1 << w); acc.append(s)
            sc[n] = step(acc, w)
        else:
            sc[n] = step([f(x, w) for x in v], w)
    best = min(sc, key=sc.get)
    res.setdefault(best if sc[best] < 0.06 else "none", 0)
    res[best if sc[best] < 0.06 else "none"] += 1
print(res)
