import sys, struct
d = open(sys.argv[1], "rb").read(); B = 0x92000000
targets = [int(x, 16) for x in sys.argv[2:]]
for o in range(0, len(d) - 4, 4):
    w = struct.unpack_from(">I", d, o)[0]
    if (w >> 26) == 18 and (w & 3) in (1, 0):
        li = w & 0x03fffffc
        if li & 0x02000000: li -= 0x04000000
        t = B + o + li
        if t in targets: print(hex(t), "<-", hex(B + o), "bl" if w & 1 else "b")
