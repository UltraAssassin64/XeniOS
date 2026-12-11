import sys, os, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
d, ver, count, langs, recs = parse(sys.argv[1])
items = [r for r in recs if r["strb_off"]]
def chain(b, off):
    frames = []
    while off < len(b):
        if b[off] == 0xFF:
            if off + 5 > len(b): return None
            us, cs = struct.unpack_from(">HH", b, off + 1); hl = 5
        else:
            if off + 2 > len(b): return None
            us, cs = 0x8000, struct.unpack_from(">H", b, off)[0]; hl = 2
        if cs == 0 or cs > 0x9000: return None
        frames.append((off, us, cs)); off += hl + cs
    return frames if off == len(b) else None
stats = collections.Counter(); starts = collections.Counter(); out = []
for r in items:
    b = d[r["strb_off"]:r["strb_off"] + r["size"]]
    found = None
    for off in range(0x40, min(len(b), 0x800)):
        f = chain(b, off)
        if f and len(f) >= 1 and f[0][2] > 64:
            found = (off, f); break
    stats[bool(found)] += 1
    if found:
        off, f = found
        # look at header bytes right before payload: is total uncompressed size stored?
        out.append((r["index"], r["name"][:22], hex(off), len(f), sum(x[1] for x in f), b[off-8:off].hex()))
print("blobs with full 0xFF/LZX-native frame chain to EOF:", stats)
for o in out[:15]: print(o)
print("payload start offsets:", collections.Counter(o[2] for o in out).most_common(8))
