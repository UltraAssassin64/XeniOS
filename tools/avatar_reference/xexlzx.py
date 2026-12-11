"""Decompress an unencrypted LZX ('normal') XEX2 to its PE image. Usage: xexlzx.py in.xex out.bin"""
import sys, os, struct, time, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lzx import decompress

def be32(b, o): return struct.unpack_from(">I", b, o)[0]
d = open(sys.argv[1], "rb").read()
pe_off = be32(d, 8); sec = be32(d, 0x10); n = be32(d, 0x14)
hdrs = dict(struct.unpack_from(">II", d, 0x18 + i*8) for i in range(n))
image_size = be32(d, sec + 4); load_addr = be32(d, sec + 0x110)
ffi = hdrs[0x3FF]
enc, comp = struct.unpack_from(">HH", d, ffi + 4)
assert enc == 0 and comp == 2, (enc, comp)
window = be32(d, ffi + 8)
bsize = be32(d, ffi + 12)
p = pe_off; stream = bytearray()
while bsize:
    nxt = p + bsize
    next_size = be32(d, p); p += 24
    while True:
        cs = struct.unpack_from(">H", d, p)[0]; p += 2
        if cs == 0: break
        stream += d[p:p+cs]; p += cs
    p = nxt; bsize = next_size
wb = window.bit_length() - 1
t = time.time()
img = decompress(bytes(stream), image_size, wb)
print("%s: window 2^%d, stream %d -> image %d (0x%X) load 0x%08X in %.1fs; MZ=%s" % (
    os.path.basename(sys.argv[1]), wb, len(stream), len(img), image_size, load_addr, time.time() - t, img[:2] == b"MZ"))
open(sys.argv[2], "wb").write(img)
