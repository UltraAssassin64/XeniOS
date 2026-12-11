"""Extract asset blobs by item name. The .toc record layout puts each item's (strb_offset, size) in the NEXT
record's first two words (record 0's slot holds the language count), so the blob for record i is read from record i+1."""
import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, v, c, l, R = parse(sys.argv[1]); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
for i in (int(x) for x in sys.argv[3:]):
    nxt = R[i + 1]
    b = d[nxt["strb_off"]:nxt["strb_off"] + nxt["size"]]
    fn = os.path.join(out, "%d_%s.strb" % (i, re.sub(r"\W+", "_", R[i]["name"])))
    open(fn, "wb").write(b); print(fn, len(b), b[:4])
