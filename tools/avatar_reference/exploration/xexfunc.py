"""List bl call targets in a function and resolve import thunks to (library, ordinal)."""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xexmap import load, be32

def import_thunks(d, hdrs, img, base):
    o = hdrs[0x103FF]; size, strsize, nlib = struct.unpack_from(">III", d, o)
    names = [x.decode() for x in d[o+12:o+12+strsize].split(b"\0") if x]
    p = o + 12 + strsize; thunks = {}; ords = {}
    for libn in range(nlib):
        lsize = be32(d, p)
        name_idx, cnt = struct.unpack_from(">HH", d, p + 0x24)
        recs = struct.unpack_from(">%dI" % cnt, d, p + 0x28)
        lib = names[libn] if libn < len(names) else "?"
        for a in recs:
            v = be32(img, a - base)
            typ, ordn = v >> 24, v & 0xFFFF
            if typ == 1: thunks[a] = (lib, ordn)
            ords.setdefault(lib, set()).add(ordn)
        p += lsize
    return thunks, ords

d, hdrs, img, base, isz = load(sys.argv[1])
thunks, ords = import_thunks(d, hdrs, img, base)
print("imports:", {k: len(v) for k, v in ords.items()})
open(sys.argv[3], "w").write("\n".join("%s 0x%04X" % (k, o) for k, v in ords.items() for o in sorted(v)))
start = int(sys.argv[2], 16)
o = start - base; calls = []
while True:
    ins = be32(img, o)
    if ins >> 26 == 18 and ins & 1 and not ins & 2:  # bl
        disp = ins & 0x03FFFFFC
        if disp & 0x02000000: disp -= 0x04000000
        tgt = base + o + disp
        calls.append((base + o, tgt, thunks.get(tgt)))
    if ins == 0x4E800020 and len(calls) >= 1 and (base + o - start) > 0x40:
        break
    o += 4
    if o - (start - base) > 0x2000: break
print("function 0x%08X .. 0x%08X" % (start, base + o))
for c in calls: print("  bl @0x%08X -> 0x%08X %s" % c)
