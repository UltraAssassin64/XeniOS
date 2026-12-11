import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table, reader
b = open(sys.argv[1], "rb").read()
ch, p0 = table(b); p0 = (0x78 + 54 * 73) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
def smooth(v, w):
    m = 1 << w
    return sum(min(abs(v[i+1]-v[i]), m - abs(v[i+1]-v[i])) for i in range(len(v)-1)) / m / max(1, len(v)-1)
def layout_A(skip=0):  # per channel: for each frame x,y,z
    read, st = reader(b, p0 + skip); q = {}
    for ci, c in enumerate(ch):
        if not any(c["w"]): continue
        for f in range(frames):
            for a in range(3):
                if c["w"][a]: q.setdefault((ci, a), []).append(read(c["w"][a]))
    return q, st["p"]
def layout_F(skip=0):
    read, st = reader(b, p0 + skip); q = {}
    comps = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
    for f in range(frames):
        for ci, a in comps: q.setdefault((ci, a), []).append(read(ch[ci]["w"][a]))
    return q, st["p"]
for name, fn in (("per-channel xyz", layout_A), ("frame-major", layout_F)):
    q, endp = fn()
    sc = [smooth(v, ch[ci]["w"][a]) for (ci, a), v in q.items()]
    print(name, "mean step", round(sum(sc)/len(sc), 4), "end byte", hex(endp // 8))
    for (ci, a), v in list(q.items())[:4]:
        print("   bone", ch[ci]["bone"], ch[ci]["kind"], a, v[:16])
