import sys, struct
b = open(sys.argv[1], "rb").read()
for k in range(int(sys.argv[2]) if len(sys.argv) > 2 else 9):
    o = 0x78 + k * 73; r = b[o:o+73]
    f = struct.unpack_from("<4f", r, 0)
    g = struct.unpack_from("<3f", r, 22)
    print(k, k % 3, " ".join("%.5g" % x for x in f), "|", r[16:18].hex(), "|B", r[18:22].hex(), " ".join("%.4g" % x for x in g), r[34:36].hex(), "|C", r[36:54].hex(), "|D", r[54:73].hex())
