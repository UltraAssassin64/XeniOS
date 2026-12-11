import sys, os, re
man = open(sys.argv[1], "rb").read()[:1000]
NS = bytes.fromhex("c8f109a19cb2e0")
ids = []
for m in re.finditer(re.escape(NS), man):
    st = m.start() - 5  # 4-byte id + 1 flag byte precede
    if st >= 0:
        ids.append((st, man[st:st+16]))
print("asset ids in manifest:", len(ids))
targets = []
for root in sys.argv[2:]:
    for dp, dn, fn in os.walk(root):
        for f in fn: targets.append(os.path.join(dp, f))
blobs = {t: open(t, "rb").read() for t in targets}
def sw32(b): return b"".join(b[i:i+4][::-1] for i in range(0, len(b), 4))
for off, a in ids:
    variants = {"full": a, "full_ns01": a[:4] + bytes([a[4] & 0x3F]) + a[5:],
                "id+ns": a[:12], "id+ns01": a[:4] + bytes([a[4] & 0x3F]) + a[5:12],
                "full_le32": sw32(a)}
    line = "  @%03x %s" % (off, a.hex())
    for k, v in variants.items():
        hits = [(os.path.basename(os.path.dirname(t)) + "/" + os.path.basename(t), b.count(v)) for t, b in blobs.items() if v in b]
        if hits: line += "\n      %s -> %s" % (k, hits[:6])
    print(line)
