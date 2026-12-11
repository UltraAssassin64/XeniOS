import sys, os, struct, collections, zlib, lzma, bz2, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, ver, count, langs, recs = parse(sys.argv[1])
items = [r for r in recs if r["strb_off"]]
def blob(r): return d[r["strb_off"]:r["strb_off"] + r["size"]]
def ent(b):
    c = collections.Counter(b); n = len(b)
    return -sum(v/n*math.log2(v/n) for v in c.values()) if n else 0

# field correlation
corr = collections.defaultdict(collections.Counter)
for r in items:
    b = blob(r)
    cat = "anim" if r["mask"] == 0x400000 else ("face" if r["mask"] in (0x100000, 0x80000, 0x200000, 0x8000, 0x2000, 0x4000, 0x40000, 0x1000000) else "other")
    corr[b[0x18:0x1C].hex()][cat] += 1
print("+0x18 value -> category:", {k: dict(v) for k, v in corr.items()})
# +0x1C LE vs size
rat = collections.Counter()
for r in items[:400]:
    b = blob(r); v = struct.unpack_from("<I", b, 0x1C)[0]
    rat[round(len(b) / max(v, 1), 1)] += 1
print("+0x1C(LE) size ratio top:", rat.most_common(5))
# entropy profile within blobs
prof = collections.defaultdict(list)
for r in items[:300]:
    b = blob(r)
    for k, (a, z) in enumerate([(0, 0x100), (0x100, 0x400), (0x400, 0x1000), (0x1000, None)]):
        seg = b[a:z]
        if len(seg) > 64: prof[k].append(ent(seg))
print("entropy by region:", {k: round(sum(v)/len(v), 2) for k, v in prof.items()})

# codec trials on 20 blobs at offsets 0x18..0x400 step 1
def trial(b):
    res = []
    for off in range(0x18, min(0x400, len(b) - 16)):
        seg = b[off:]
        for name, fn in (("zlib", lambda s: zlib.decompressobj().decompress(s, 4096)),
                         ("deflate", lambda s: zlib.decompressobj(-15).decompress(s, 4096)),
                         ("gzip", lambda s: zlib.decompressobj(31).decompress(s, 4096))):
            try:
                out = fn(seg)
                if len(out) >= 64: res.append((name, hex(off), len(out)))
            except Exception:
                pass
    for name, kw in (("xz/auto", dict(format=lzma.FORMAT_AUTO)),):
        for off in range(0x18, 0x200):
            try:
                out = lzma.LZMADecompressor(**kw).decompress(b[off:], 4096)
                if len(out) >= 64: res.append((name, hex(off), len(out)))
            except Exception: pass
    for off in range(0x18, 0x200):
        try:
            out = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA1}]).decompress(b[off:], 4096)
            if len(out) >= 256: res.append(("lzma1raw", hex(off), len(out)))
        except Exception: pass
    j = b.find(b"BZh")
    if j != -1:
        try: res.append(("bz2", hex(j), len(bz2.decompress(b[j:]))))
        except Exception: pass
    return res

sample = items[1:8] + items[100:105] + items[800:805]
for r in sample:
    t = trial(blob(r))
    print("trial", r["index"], r["name"][:24], "hits:", t[:5])
# LZX native framing check: look for 0xFF followed by plausible BE sizes
ff = 0
for r in sample:
    b = blob(r)
    for off in range(0x18, 0x200):
        if b[off] == 0xFF:
            us, cs = struct.unpack_from(">HH", b, off + 1)
            if 0 < cs <= len(b) and 0 < us <= 0x8000 and cs < us:
                ff += 1; print("  0xFF-frame candidate", r["index"], hex(off), us, cs); break
print("ff candidates", ff)
