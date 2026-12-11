import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import raw_samples
b = open(sys.argv[1], "rb").read()
ch, frames, q = raw_samples(b, "frame")
def rev(v, w): return int(format(v, "0%db" % w)[::-1], 2)
for key in list(q.keys())[:3]:
    ci, a = key; w = ch[ci]["w"][a]; v = q[key]
    print("bone", ch[ci]["bone"], "axis", a, "w", w)
    print("   raw ", v[:24])
    print("   rev ", [rev(x, w) for x in v[:24]])
    print("   bin ", [format(x, "0%db" % w) for x in v[1:7]])
