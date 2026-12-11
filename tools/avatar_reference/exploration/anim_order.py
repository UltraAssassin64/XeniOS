import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table, reader
b = open(sys.argv[1], "rb").read()
ch, _ = table(b); p0 = (0x78 + 54 * 73) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
base = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
orders = {
    "chan,axis": base,
    "axis,chan": sorted(base, key=lambda k: (k[1], k[0])),
    "chan,axis_rev": sorted(base, key=lambda k: (k[0], -k[1])),
    "axis_rev,chan": sorted(base, key=lambda k: (-k[1], k[0])),
    "width-desc": sorted(base, key=lambda k: (-ch[k[0]]["w"][k[1]], k[0], k[1])),
    "width-asc": sorted(base, key=lambda k: (ch[k[0]]["w"][k[1]], k[0], k[1])),
}
def score(order, msb=False):
    read, st = reader(b, p0)
    q = {k: [] for k in order}
    for f in range(frames):
        for k in order:
            v = read(ch[k[0]]["w"][k[1]])
            q[k].append(v)
    good = 0
    for k, v in q.items():
        m = 1 << ch[k[0]]["w"][k[1]]
        s = sum(min(abs(v[i+1]-v[i]), m-abs(v[i+1]-v[i])) for i in range(len(v)-1)) / m / (len(v)-1)
        good += s < 0.06
    return good, len(order)
for n, o in orders.items(): print(n, score(o))
