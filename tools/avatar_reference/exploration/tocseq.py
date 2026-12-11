import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tocfull import parse
d, count, recs = parse(sys.argv[1])
a, b = int(sys.argv[2]), int(sys.argv[3])
for r in recs[a:b]:
    kind = "DATA" if r["names"][0] == 0 else ("ITEM" if r["strb_off"] == 0 else "ITEM+BLOB")
    print(r["index"], kind, hex(r["strb_off"]), r["size"], hex(r["mask"]), r["flags"], hex(r["f_a0"]), r["f_a4"], r["asset_id"][:8], r["name0"][:30] if kind != "DATA" else "")
