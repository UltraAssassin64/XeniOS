"""Type-2 blocks (eyes, eyebrows, mouths ...): chunked LZX like meshes; payload = one 0x21-byte texture header
(same bit layout as mesh texture records, without the 8-byte destination prefix) + slices (expression frames)."""
import sys, os, struct, re, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
from strb_blocks import walk
from lzx import decompress
from mesh_tex import read_textures, untile, swap16, dxt_decode, write_png

def unchunk(x):
    out = bytearray(); o = 0
    while o + 12 <= len(x):
        cs, off, us = struct.unpack_from("<III", x, o)
        if cs == 0: break
        out += decompress(x[o + 12:o + 12 + cs], us, 15); o += 12 + cs
    return bytes(out)

d, v, c, l, R = parse(sys.argv[1]); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
want = sys.argv[3:]
summary = collections.Counter()
for i in range(len(R) - 1):
    nx = R[i + 1]
    if not nx["strb_off"]: continue
    b = d[nx["strb_off"]:nx["strb_off"] + nx["size"]]
    try: blocks = list(walk(b, False))
    except Exception: continue
    for p, t, sz, cn, da in blocks:
        if t != 2: continue
        u = unchunk(b[da:da + sz])
        texs, end = read_textures(b"\0" * 8 + u, 0, 1)
        tx = texs[0]
        summary[(hex(tx["fmt"]), tx["width"], tx["height"], tx["count"], R[i]["mask"])] += 1
        if any(w.lower() in R[i]["name"].lower() for w in want):
            name = "%d_%s" % (i, re.sub(r"\W+", "_", R[i]["name"]))
            for si, raw in enumerate(tx["data"]):
                lin, bw, bh, bpb = untile(tx, swap16(raw)); W, H, px = dxt_decode(lin, bw, bh, bpb)
                write_png(os.path.join(out, "%s_%d.png" % (name, si)), W, H, px)
            print(name, hex(tx["fmt"]), tx["width"], tx["height"], "slices", tx["count"], "end ok" if end == len(u) + 8 else "end %x/%x" % (end, len(u) + 8))
for k, n in summary.most_common(): print("  fmt %s %dx%d slices=%d mask=%X : %d items" % (*k, n))
