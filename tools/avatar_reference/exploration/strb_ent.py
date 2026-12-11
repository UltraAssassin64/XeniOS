import sys, os, struct, collections, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, ver, count, langs, recs = parse(sys.argv[1])
def ent(b):
    c = collections.Counter(b); n = len(b)
    return -sum(v/n*math.log2(v/n) for v in c.values()) if n else 0
cats = collections.defaultdict(list)
for r in recs:
    if not r["strb_off"]: continue
    b = d[r["strb_off"]:r["strb_off"] + r["size"]]
    cat = {0x400000: "anim", 0x1000000: "facefeat?", 0x40000: "eyeshadow?", 0x2: "body", 0x1: "head"}.get(r["mask"], "clothing/other")
    if r["mask"] in (0x100000, 0x80000, 0x200000, 0x8000, 0x2000, 0x4000): cat = "face shapes"
    cats[cat].append((ent(b[0x60:]), len(b), b.count(b"\x00\x00\x80\x3f"), b.count(b"\x3f\x80\x00\x00"), r["name"]))
for k, v in cats.items():
    print("%-15s n=%4d mean_entropy=%.2f mean_size=%6d  f32(1.0)LE hits/blob=%.2f BE=%.2f" % (k, len(v), sum(x[0] for x in v)/len(v), sum(x[1] for x in v)/len(v), sum(x[2] for x in v)/len(v), sum(x[3] for x in v)/len(v)))
# smallest blob dump
sm = min((r for r in recs if r["strb_off"]), key=lambda r: r["size"])
b = d[sm["strb_off"]:sm["strb_off"] + sm["size"]]
print("smallest:", sm["index"], sm["name"], sm["size"])
for k in range(0, len(b), 32): print("  %03x %s" % (k, b[k:k+32].hex()))
