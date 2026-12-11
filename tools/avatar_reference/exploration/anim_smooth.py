import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import table, reader
b = open(sys.argv[1], "rb").read()
ch, _ = table(b); p0 = (0x78 + 54 * 73) * 8
frames = struct.unpack_from("<I", b, 0x48)[0]
read, st = reader(b, p0)
comps = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
q = {k: [] for k in comps}
for f in range(frames):
    for ci, a in comps: q[(ci, a)].append(read(ch[ci]["w"][a]))
for (ci, a) in comps:
    v = q[(ci, a)]; w = ch[ci]["w"][a]; m = 1 << w
    s = sum(min(abs(v[i+1]-v[i]), m-abs(v[i+1]-v[i])) for i in range(len(v)-1)) / m / (len(v)-1)
    print("bone %2d %s ax%d w%2d step %.3f %s" % (ch[ci]["bone"], ch[ci]["kind"], a, w, s, v[:8]))
print("end byte", hex(st["p"] // 8), "s0", hex(struct.unpack_from("<I", b, 0x60)[0]))
