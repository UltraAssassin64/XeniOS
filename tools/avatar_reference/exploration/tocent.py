import sys, struct
d = open(sys.argv[1], "rb").read()
hdr = int(sys.argv[2], 16); stride = 0x10C
for i in [int(x) for x in sys.argv[3].split(",")]:
    o = hdr + i * stride
    e = d[o:o+stride]
    print("entry", i, "@%x" % o)
    for k in range(0, stride, 32): print("  +%03x %s" % (k, e[k:k+32].hex()))
