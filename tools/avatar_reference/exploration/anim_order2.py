import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table, reader
b = open(sys.argv[1], "rb").read()
ch, p0 = table(b); p0 = (0x70 + 0xF6E) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
def comps(bone_order, chan_order=(0, 1, 2), axis_order=(0, 1, 2)):
    out = []
    for bone in bone_order:
        for k in chan_order:
            ci = bone * 3 + k
            for a in axis_order:
                if ch[ci]["w"][a]: out.append((ci, a))
    return out
def score(order):
    read, st = reader(b, p0)
    q = {k: [] for k in order}
    for f in range(frames):
        for k in order: q[k].append(read(ch[k[0]]["w"][k[1]]))
    good = 0; tot = 0
    for k, v in q.items():
        m = 1 << ch[k[0]]["w"][k[1]]
        s = sum(abs(v[i+1]-v[i]) for i in range(len(v)-1)) / m / (len(v)-1)
        good += s < 0.05; tot += s
    return good, len(order), round(tot / len(order), 4), q
fw = list(range(71)); rv = fw[::-1]
for name, o in (("fwd", comps(fw)), ("rev bones", comps(rv)), ("rev bones, rev chan", comps(rv, (2, 1, 0))),
                ("fwd, rev axis", comps(fw, (0, 1, 2), (2, 1, 0))), ("rev bones, rev axis", comps(rv, (0, 1, 2), (2, 1, 0)))):
    g, n, m, q = score(o)
    print("%-22s smooth %3d/%d mean step %.4f" % (name, g, n, m))
