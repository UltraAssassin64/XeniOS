import sys, re, collections, struct
d = open(sys.argv[1], "rb").read()
names = [(m.start(), m.group().decode("utf-16-be")) for m in re.finditer(rb"(?:\x00[\x20-\x7e]){4,}", d)]
open(sys.argv[2], "w", encoding="utf-8").write("\n".join("%08x %s" % n for n in names))
print("utf16be names:", len(names), "span", hex(names[0][0]), hex(names[-1][0]))
cats = collections.Counter(n.split()[0] for _, n in names)
print(cats.most_common(30))
kw = ["Walk", "Wave", "Sign", "Carry", "Skeleton", "Body", "Head", "Idle", "Dash", "Boot"]
for k in kw:
    hits = [n for _, n in names if k.lower() in n.lower()]
    print(k, len(hits), hits[:8])
print("header u32s:", [hex(x) for x in struct.unpack_from(">16I", d, 0x10)])
# region before first name and after last
print("pre-names region entropy-ish sample:", d[0x40:0xc0].hex())
