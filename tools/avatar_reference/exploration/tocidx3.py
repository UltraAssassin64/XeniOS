import sys, re, collections
d = open(sys.argv[1], "rb").read()
NS = bytes.fromhex("c8f109a19cb2e0")
locs = [m.start() for m in re.finditer(re.escape(NS), d)][1:]
ids = [d[x-5:x-1] for x in locs]
byty = collections.Counter(i[2:].hex() for i in ids)
print("TOC ids:", len(ids), "unique", len(set(ids)), "by low u16:", byty.most_common(10))
items = sorted(set(i.hex() for i in ids))
print("sample:", items[:10], items[-10:])
for w in sys.argv[2].split(","):
    b = bytes.fromhex(w)
    exact = b in set(ids)
    same_item = [i.hex() for i in set(ids) if i[:2] == b[:2]]
    print(w, "exact" if exact else "-", "same item no.:", same_item[:6])
