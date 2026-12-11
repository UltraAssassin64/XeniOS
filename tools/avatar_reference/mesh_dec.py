"""Avatar mesh (STRB block type 3) decoder - stage 1: decompress + headers.  Code refs: dash FUN_9275dbd0 / FUN_9275d918 / FUN_9275a4b8."""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lzx import decompress
from strb_blocks import walk

class BitBuf:
    def __init__(s, d): s.d = d
    def get(s, bitoff, n):
        v = int.from_bytes(s.d[bitoff >> 3:(bitoff >> 3) + 9].ljust(9, b"\0"), "little") >> (bitoff & 7)
        return v & ((1 << n) - 1)

def mesh_payload(b):
    for p, t, size, cnt, data in walk(b, False):
        if t == 3:
            d = b[data:data + size]; out = bytearray(); o = 0
            # chunks: u32 compressed size, u32 output offset, u32 output size, LZX data (32 KB window, fresh per chunk)
            while o + 12 <= len(d):
                cs, off, us = struct.unpack_from("<III", d, o)
                if cs == 0: break
                assert off == len(out), (off, len(out))
                out += decompress(d[o + 12:o + 12 + cs], us, 15); o += 12 + cs
            return bytes(out)
    return None

class Reader:
    def __init__(s, d, pos=0): s.d = d; s.p = pos
    def take(s, n): v = s.d[s.p:s.p + n]; s.p += n; return v

def parse(u, verbose=True):
    r = Reader(u)
    hb = BitBuf(r.take(0x30))
    H = [hb.get(i * 32, 32) for i in range(12)]
    if verbose: print("top header", [hex(x) for x in H])
    nsub, nx = H[5], H[6]
    subs = []
    for i in range(nsub):
        start = r.p
        sb = BitBuf(r.take(0x21))
        s = dict(id=sb.get(0, 32), nelem=sb.get(0x20, 5), tris=sb.get(0x25, 32), verts=sb.get(0x45, 32),
                 fmt=sb.get(0x65, 32), stride=sb.get(0x85, 32), f1f4=sb.get(0xa5, 32), off_v=sb.get(0xc5, 32), off_i=sb.get(0xe5, 32))
        els = []
        for k in range(s["nelem"]):
            eb = BitBuf(r.take(0x18))
            t = eb.get(0, 32); a = eb.get(32, 32)
            if t == 1: els.append((t, a, eb.get(64, 16), eb.get(80, 16), eb.get(96, 32)))
            else: els.append((t, a, *[eb.get(64 + 32 * j, 32) for j in range(4)]))
        s["elems"] = els; s["hdr_at"] = start; s["data_at"] = r.p
        if verbose:
            print("submesh", i, {k: (hex(v) if isinstance(v, int) else v) for k, v in s.items() if k != "elems"})
            for e in els: print("    elem", e)
        subs.append(s)
        break  # vertex payload layout not yet known
    return H, subs, r

if __name__ == "__main__":
    for fn in sys.argv[1:]:
        b = open(fn, "rb").read(); u = mesh_payload(b)
        print("==", os.path.basename(fn), "decompressed", len(u))
        open(fn[:-5] + ".bin", "wb").write(u)
        H, subs, r = parse(u)
        print("  next bytes @%x:" % r.p, u[r.p:r.p + 64].hex(" "))
