import sys, re, struct, math, collections
d = open(sys.argv[1], "rb").read()
names = open(sys.argv[2], encoding="utf-8").read().splitlines()
print([n[9:] for n in names if n[9:].startswith("Animation")])
for mg in (b"\x0f\xf5\x12\xee", b"\x0f\xf5\x12\xed", b"\x0f\xf5\x12\xef", b"STRB", b"XMEM", b"LZX"):
    print(mg, len([m.start() for m in re.finditer(re.escape(mg), d)]), [hex(m.start()) for m in re.finditer(re.escape(mg), d)][:5])
def ent(b):
    c = collections.Counter(b); n = len(b); return -sum(v/n*math.log2(v/n) for v in c.values())
# entropy map in 256KB steps
step = 0x40000
print(" ".join("%.1f" % ent(d[i:i+step]) for i in range(0, len(d), step)))
print("0x40 region:", d[0x40:0x40+0x80].hex())
i = 0x53e48 - 0x100
print("before names:", d[i:i+0x100].hex())
print("after names:", d[0x9e000:0x9e080].hex())
