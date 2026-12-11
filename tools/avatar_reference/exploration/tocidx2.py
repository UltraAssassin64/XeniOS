import sys, re, collections
d = open(sys.argv[1], "rb").read()
NS = bytes.fromhex("c8f109a19cb2e0")
locs = [m.start() for m in re.finditer(re.escape(NS), d)]
for x in locs[1:15]: print(hex(x), d[x-12:x].hex(), "|", d[x:x+7].hex(), "|", d[x+7:x+24].hex())
# gaps between entries
gaps = collections.Counter(b - a for a, b in zip(locs[1:], locs[2:]))
print(gaps.most_common(5))
# collect 5 bytes before NS -> candidate ids
ids = collections.Counter(d[x-5:x].hex() for x in locs)
want = sys.argv[2].split(",")
for w in want:
    print(w, [ (hex(x), d[x-12:x+12].hex()) for x in locs if d[x-5:x-1].hex() == w or d[x-5:x-3].hex()== w[:4] and False][:3])
