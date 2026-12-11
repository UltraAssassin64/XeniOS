import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, v, c, l, recs = parse(sys.argv[1]); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
want = set(int(x) for x in sys.argv[3:])
for r in recs:
    if r["index"] in want and r["strb_off"]:
        b = d[r["strb_off"]:r["strb_off"] + r["size"]]
        fn = os.path.join(out, "%d_%s.strb" % (r["index"], r["name"].replace(" ", "_")))
        open(fn, "wb").write(b)
        print(fn, len(b), "mask %X" % r["mask"])
        print("  ", b[:0x60].hex(" ", 4))
