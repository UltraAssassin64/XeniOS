"""Vertex stream decoder for avatar meshes (formats 1/2/3 -> stride 0x20/0x24/0x28).
Code refs: FUN_9275b140/9275afa0/9275b338 (0x37-byte header), FUN_9275ad78, FUN_9275b098, FUN_9275af40, FUN_9275b460, FUN_9275b918."""
import sys, os, struct, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import BitBuf, mesh_payload, parse

K = (2.0, 2.0 * math.sqrt(6.0) / 3.0, math.sqrt(3.0))
f32 = lambda u: struct.unpack("<f", struct.pack("<I", u))[0]
EXTRA = {f: 2 * f - 2 for f in range(1, 7)}   # fmt f carries 2*f raw u16 (f UV pairs); fixed bits = 0x20*f (FUN_9275bc68..cfa8)

def read_vertices(u, pos, fmt):
    h = BitBuf(u[pos:pos + 0x37])
    n = h.get(0, 32)
    tol = f32(h.get(0x20, 32)); base = [f32(h.get(0x40 + 32 * i, 32)) for i in range(3)]
    wp = [h.get(0xa0 + 6 * i, 6) for i in range(3)]
    B1, W1 = h.get(0xb2, 32), h.get(0xd2, 32)
    B2, W2, B3, W3 = h.get(0xf2, 32), h.get(0x112, 32), h.get(0x132, 32), h.get(0x152, 32)
    B4, W4 = h.get(0x172, 32), h.get(0x192, 32)
    bpv = sum(wp) + W1 + W2 + W3 + W4 + 32 + 16 * EXTRA[fmt]
    hdr = dict(n=n, tol=tol, base=base, wpos=wp, W=(W1, W2, W3, W4), B=(B1, B2, B3, B4), bpv=bpv)
    data = BitBuf(u[pos:])
    p = 0x1b2
    s = [tol * k for k in K]
    verts = []
    for i in range(n):
        qx = data.get(p, wp[0]); qy = data.get(p + wp[0], wp[1]); qz = data.get(p + wp[0] + wp[1], wp[2]); p += sum(wp)
        y = base[1] + qy * s[1]
        z = base[2] + qz * s[2] + (s[2] / 3 if qy & 1 else 0)
        x = base[0] + qx * s[0] + (s[0] / 2 if (qy ^ qz) & 1 else 0)
        a = data.get(p, W1) + B1; p += W1
        b_ = data.get(p, W2) + B2; p += W2
        c = data.get(p, W3) + B3; p += W3
        d = data.get(p, W4) + B4; p += W4
        h16 = []
        for k in range(2 + EXTRA[fmt]):
            v = data.get(p, 16); p += 16
            h16.append(v)                                  # little-endian float16 (FUN_9275a0c0 byte-swaps for the BE CPU)
        verts.append(((x, y, z), a & 0xffffffff, b_ & 0xffffffff, c & 0xffffffff, d & 0xffffffff, h16))
    end = pos + (n * bpv + 0x1b9) // 8
    return hdr, verts, end

def half(v):
    return struct.unpack("<e", struct.pack("<H", v))[0]

def dec3n(v):   # 11:11:10 signed normalised (x lowest bits)
    def sx(val, bits):
        m = 1 << (bits - 1)
        return ((val ^ m) - m) / (m - 1)
    return (sx(v & 0x7ff, 11), sx((v >> 11) & 0x7ff, 11), sx(v >> 22, 10))

if __name__ == "__main__":
    for fn in sys.argv[1:]:
        b = open(fn, "rb").read(); u = mesh_payload(b)
        H, subs, r = parse(u, False); s0 = subs[0]
        hdr, V, end = read_vertices(u, s0["data_at"], s0["fmt"])
        print("==", os.path.basename(fn), {k: v for k, v in hdr.items()}, "vertex block end @%x" % end)
        xs = [v[0] for v in V]
        print("   bbox", [round(min(c[i] for c in xs), 3) for i in range(3)], [round(max(c[i] for c in xs), 3) for i in range(3)])
        for v in V[:6]:
            n = dec3n(v[1])
            print("   pos", tuple(round(c, 4) for c in v[0]), "a %08x |n|=%.3f" % (v[1], math.sqrt(sum(c * c for c in n))),
                  "b %08x c %08x d %08x" % (v[2], v[3], v[4]), "h16", ["%04x=%.4f" % (h, half(h)) for h in v[5]])
        print("   next bytes:", u[end:end + 48].hex(" "))
