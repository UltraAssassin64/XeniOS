import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_heads import clips
def bits_reader(d, bitpos):
    def read(n):
        nonlocal bitpos
        v = int.from_bytes(d[bitpos >> 3:(bitpos >> 3) + 10], "little") >> (bitpos & 7)
        bitpos += n
        return v & ((1 << n) - 1)
    return read, lambda: bitpos
for name, b in clips():
    if b[0x2E] != 4 or b[0x3C:0x3E] != b"\x01\x00": continue
    read, pos = bits_reader(b, 0x78 * 8)
    tot = 0; nz = 0
    for k in range(213):
        read(32); read(32); read(32); read(32)
        w = [read(6) for _ in range(3)]; tot += sum(w); nz += any(w)
    frames = struct.unpack_from("<I", b, 0x48)[0]; s0 = struct.unpack_from("<I", b, 0x60)[0]
    avail = s0 * 8 - pos()
    print("%-34s frames=%4d bits/frame=%5d animated_ch=%3d avail=%7d need=%7d diff=%6d  avail/bpf=%.2f" % (name[:34], frames, tot, nz, avail, tot * frames, avail - tot * frames, avail / tot if tot else 0))
