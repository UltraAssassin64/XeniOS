import sys, os, struct, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
def clips():
    d, v, c, l, recs = parse(sys.argv[1])
    for r in recs:
        if r["mask"] == 0x400000 and r["strb_off"]:
            yield "T%d %s" % (r["index"], r["name"].replace("Animation ", "")), d[r["strb_off"]:r["strb_off"] + r["size"]]
    for p in sorted(glob.glob(os.path.join(sys.argv[2], "*.bin"))):
        b = open(p, "rb").read()
        if b[:4] == b"STRB": yield "D " + os.path.basename(p)[:-4], b
if __name__ == "__main__":
    for n, b in clips():
        print("%-36s %6d %s" % (n[:36], len(b), b[0x18:0x80].hex()))
