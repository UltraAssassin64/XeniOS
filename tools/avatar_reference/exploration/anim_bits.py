import sys, struct
b = open(sys.argv[1], "rb").read()
class BR:
    def __init__(s, d, byte_off): s.d = d; s.pos = byte_off * 8
    def read(s, n):
        v = 0
        for i in range(n):
            bit = (s.d[s.pos >> 3] >> (s.pos & 7)) & 1
            v |= bit << i; s.pos += 1
        return v
    def f32(s): return struct.unpack("<f", struct.pack("<I", s.read(32)))[0]
r = BR(b, 0x78)
k = 0
while True:
    start = r.pos
    tol = r.f32()
    if abs(tol - 7.0711e-6) > 1e-9: print("stop at sub", k, "bitpos", start, "byte", hex(start // 8), "tol", tol); break
    x, y, z = r.f32(), r.f32(), r.f32()
    w = [r.read(6) for _ in range(3)]
    if k < 40 or k % 20 == 0: print(k, "%d" % (k % 3), "base=(%.5f, %.5f, %.5f)" % (x, y, z), "bits", w)
    k += 1
print("total sub-records", k)

r2 = BR(b, 0x78); tot = 0; chans = []
for k in range(213):
    r2.f32(); base = [r2.f32() for _ in range(3)]; w = [r2.read(6) for _ in range(3)]; tot += sum(w); chans.append((base, w))
frames = struct.unpack_from("<I", b, 0x48)[0]; s0 = struct.unpack_from("<I", b, 0x60)[0]
print("bits/frame", tot, "frames", frames, "table end bit", r2.pos, "s0", hex(s0), "avail bits", s0 * 8 - r2.pos, "need", tot * frames)
