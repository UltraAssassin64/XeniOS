import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lzx import decompress
for fn in sys.argv[1:]:
    b = open(fn, "rb").read(); d = b[0x48:]
    for off in (0, 4, 8, 12, 16):
        for wb in (15, 16, 17):
            for ol in (struct.unpack_from("<I", d, 0)[0], 0x8000, 200000):
                try:
                    o = decompress(d[off:], ol, wb)
                    print(os.path.basename(fn), "off", off, "wb", wb, "outlen", ol, "-> OK", len(o), o[:48].hex(" "))
                except Exception as e:
                    pass
