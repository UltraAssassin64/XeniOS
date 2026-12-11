import sys
d = open(sys.argv[1], "rb").read()
for h in sys.argv[2].split(","):
    b = bytes.fromhex(h)
    j = d.find(b); n = 0
    while j != -1 and n < 2:
        print(h, "@%x" % j)
        for k in range(j - 0x40, j + 0x40, 0x20): print("   %x %s" % (k, d[k:k+0x20].hex()))
        j = d.find(b, j + 1); n += 1
