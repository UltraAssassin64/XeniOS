"""Resolve avatar manifest (XPROFILE_GAMERCARD_AVATAR_INFO_1 payload) against AvatarAssetPack.toc.
Finding: asset id = u16 toc_record_index, u16 gender flags (1=male,2=female,3=both), c1c8f109a19cb2e0, ...;
each id is preceded in the manifest by a u32 component mask that equals the TOC record's mask."""
import sys, os, struct, csv
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, ver, count, langs, recs = parse(sys.argv[1])
man = open(sys.argv[2], "rb").read()[:1000]
NS = bytes.fromhex("c1c8f109a19cb2e0")
rows = []
j = man.find(NS)
while j != -1:
    s = j - 4
    idx, gender = struct.unpack_from(">HH", man, s)
    mmask = struct.unpack_from(">I", man, s - 4)[0]
    r = recs[idx] if idx < len(recs) else None
    rows.append(dict(manifest_off="0x%03X" % s, index=idx, gender=gender, manifest_mask="0x%X" % mmask,
                     toc_mask="0x%X" % r["mask"] if r else "", mask_match=(r is not None and r["mask"] == mmask),
                     name=r["name"] if r else "", strb_offset="0x%X" % r["strb_off"] if r and r["strb_off"] else "", size=r["size"] if r else ""))
    j = man.find(NS, j + 1)
with open(sys.argv[3], "w", newline="", encoding="utf-8") as f:
    w = csv.DictWriter(f, fieldnames=list(rows[0].keys())); w.writeheader(); w.writerows(rows)
for r in rows: print(r)
print("matched masks:", sum(r["mask_match"] for r in rows), "/", len(rows))
