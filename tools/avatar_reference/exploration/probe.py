import sys, os, math, re, collections
def entropy(b):
    if not b: return 0
    c = collections.Counter(b); n = len(b)
    return -sum(v/n*math.log2(v/n) for v in c.values())
def strings(d, n=6, maxn=40, pat=None):
    out = []
    for m in re.finditer(rb"[\x20-\x7e]{%d,}" % n, d):
        s = m.group().decode()
        if pat and not re.search(pat, s, re.I): continue
        out.append((hex(m.start()), s[:120]))
        if len(out) >= maxn: break
    return out
def u16strings(d, n=5, maxn=40, pat=None):
    out = []
    for m in re.finditer(rb"(?:[\x20-\x7e]\x00){%d,}" % n, d):
        s = m.group().decode("utf-16-le")
        if pat and not re.search(pat, s, re.I): continue
        out.append((hex(m.start()), s[:120]))
        if len(out) >= maxn: break
    return out
for p in sys.argv[2:]:
    with open(p, "rb") as f: d = f.read()
    print("=====", os.path.basename(p), len(d))
    print(" head:", d[:64].hex())
    for off in (0, len(d)//4, len(d)//2, len(d)-65536):
        off = max(0, off); print(" entropy@%x: %.3f" % (off, entropy(d[off:off+65536])))
    print(" ascii:", strings(d, pat=sys.argv[1] if sys.argv[1] != "-" else None, maxn=30))
    print(" utf16:", u16strings(d, pat=sys.argv[1] if sys.argv[1] != "-" else None, maxn=30))
