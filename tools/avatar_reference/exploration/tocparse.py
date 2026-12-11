import sys, re, struct, collections
d = open(sys.argv[1], "rb").read()
strb = [m.start() for m in re.finditer(b"STRB", d)]
sset = set(strb)
# find BE u32 references to STRB offsets in the index region
idx_end = 0x53e48
refs = []
for i in range(0, idx_end - 4):
    v = struct.unpack_from(">I", d, i)[0]
    if v in sset: refs.append((i, v))
print("STRB blobs", len(strb), "refs in index", len(refs))
print("first refs", [(hex(a), hex(b)) for a, b in refs[:6]])
gaps = collections.Counter(b[0] - a[0] for a, b in zip(refs, refs[1:]))
print("ref gaps", gaps.most_common(6))
# inspect structure around first 3 refs
for a, v in refs[:3]:
    print("ref@%x ->%x" % (a, v))
    print("   before:", d[a-0x50:a].hex())
    print("   after: ", d[a:a+0x40].hex())
