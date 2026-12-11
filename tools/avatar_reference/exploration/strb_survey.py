"""Survey STRB blobs: header fields + codec trials. stdlib only."""
import sys, os, struct, collections, zlib, lzma, bz2, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse

def blobs():
    d, ver, count, langs, recs = parse(sys.argv[1])
    for r in recs:
        if r["strb_off"]:
            yield "toc:%d:%s" % (r["index"], r["name"][:30]), d[r["strb_off"]:r["strb_off"] + r["size"]]
    for p in sys.argv[2:]:
        b = open(p, "rb").read()
        if b[:4] == b"STRB":
            yield "file:" + os.path.basename(p), b
        else:  # embedded (xex)
            j = b.find(b"STRB"); k = 0
            while j != -1:
                yield "emb:%s@%x" % (os.path.basename(p), j), b[j:j + 0x40000]
                j = b.find(b"STRB", j + 4); k += 1

def ent(b):
    if not b: return 0
    c = collections.Counter(b); n = len(b)
    return -sum(v/n*math.log2(v/n) for v in c.values())

allb = list(blobs())
print("blobs:", len(allb))
# per-offset constancy of first 0x60 bytes
L = 0x60
toc = [b for n, b in allb if n.startswith("toc")]
for off in range(0, L, 4):
    vals = collections.Counter(b[off:off+4].hex() for b in toc)
    print("+%02x distinct=%4d top=%s" % (off, len(vals), vals.most_common(3)))
# hypothesis: field@0x1C? relates to size
print("\nsamples:")
for n, b in allb[:4] + [x for x in allb if x[0].startswith(("file", "emb"))][:6]:
    print(n, len(b), b[:0x60].hex())
