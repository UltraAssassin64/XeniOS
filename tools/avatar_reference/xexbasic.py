"""Unpack an unencrypted 'basic'-compressed XEX2 (comp=1) to its PE image. Usage: xexbasic.py in.xex out.bin"""
import sys, struct
d = open(sys.argv[1], "rb").read(); be = lambda o: struct.unpack_from(">I", d, o)[0]
pe = be(8); n = be(0x14); h = dict(struct.unpack_from(">II", d, 0x18 + 8 * i) for i in range(n)); f = h[0x3FF]
size = be(f); enc, comp = struct.unpack_from(">HH", d, f + 4); assert enc == 0 and comp == 1
img = bytearray(); p = pe
for k in range((size - 8) // 8):
    ds, zs = struct.unpack_from(">II", d, f + 8 + 8 * k); img += d[p:p + ds] + bytes(zs); p += ds
open(sys.argv[2], "wb").write(img); print(sys.argv[1], "->", len(img), "bytes, MZ" if img[:2] == b"MZ" else "NOT MZ")
