import sys, os, collections, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, ver, count, langs, recs = parse(sys.argv[1])
man = open(sys.argv[2], "rb").read()[:1000]
NS = bytes.fromhex("c8f109a19cb2e0")
mids = []
i = man.find(NS)
while i != -1:
    mids.append(man[i-5:i+11]); i = man.find(NS, i + 1)
print("manifest ids:", [m[:4].hex() for m in mids])
tocids = {r["asset_id"][:8]: r for r in recs if r["asset_id"]}
tocitems = collections.defaultdict(list)
for r in recs:
    if r["asset_id"]: tocitems[r["asset_id"][:4]].append(r["asset_id"][:8])
for m in mids:
    k = m[:4].hex()
    print(" ", k, "exact" if k in tocids else "-", "same item_no:", tocitems.get(k[:4], []))
# STRB header ID check
hits = collections.Counter(); samples = []
for r in recs:
    if not r["strb_off"]: continue
    b = d[r["strb_off"]: r["strb_off"] + 0x400]
    j = b.find(NS)
    hits[(bool(r["asset_id"]), j >= 0)] += 1
    if j >= 0 and len(samples) < 6: samples.append((r["index"], r["name"][:24], r["asset_id"][:8], hex(j), b[j-5:j+11].hex()))
print("blob header contains namespace (has_toc_id, found):", hits)
print(samples)
ids_in_blobs = set()
for r in recs:
    if r["strb_off"]:
        b = d[r["strb_off"]: r["strb_off"] + r["size"]]
        j = b.find(NS)
        while j != -1:
            ids_in_blobs.add(b[j-5:j-1].hex()); j = b.find(NS, j + 1)
print("distinct ids in blob bodies:", len(ids_in_blobs), "manifest hits:", [m[:4].hex() for m in mids if m[:4].hex() in ids_in_blobs])
