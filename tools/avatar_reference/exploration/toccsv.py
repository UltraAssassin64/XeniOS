import sys, csv, collections, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tocfull import parse
path, out = sys.argv[1], sys.argv[2]
d, count, recs = parse(path)
with open(out, "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f)
    w.writerow(["index", "english_name", "asset_id", "item_no", "type", "component_mask", "flags3", "field_a0", "field_a4", "strb_offset", "size", "is_strb"])
    for r in recs:
        aid = r["asset_id"]
        w.writerow([r["index"], r["name0"], aid, aid[:4] if aid else "", aid[4:8] if aid else "",
                    "0x%X" % r["mask"], r["flags"], "0x%X" % r["f_a0"], r["f_a4"], "0x%X" % r["strb_off"], r["size"], r["is_strb"]])
print(os.path.basename(path), "records", len(recs), "with_id", sum(1 for r in recs if r["asset_id"]),
      "strb", sum(r["is_strb"] for r in recs), "no_strb", [ (r["index"], r["name0"], hex(r["strb_off"]), r["size"]) for r in recs if not r["is_strb"]][:12])
print("masks", collections.Counter(hex(r["mask"]) for r in recs).most_common(25))
print("flags3", collections.Counter(r["flags"] for r in recs).most_common(10))
noid = [r for r in recs if not r["asset_id"]]
print("no-id", len(noid), "a0 range", hex(min(r["f_a0"] for r in noid)), hex(max(r["f_a0"] for r in noid)), "a4", collections.Counter(r["f_a4"] for r in noid))
wid = [r for r in recs if r["asset_id"]]
print("with-id a0 range", hex(min(r["f_a0"] for r in wid)), hex(max(r["f_a0"] for r in wid)), "a4", collections.Counter(r["f_a4"] for r in wid))
print("dup a0 in no-id:", len(noid) - len(set(r["f_a0"] for r in noid)))
print("first no-id non-animation samples:", [(r["index"], r["name0"], hex(r["f_a0"]), hex(r["mask"])) for r in noid if r["mask"] != 0x400000][:15])
