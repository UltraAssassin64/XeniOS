import sys, re
d = open(sys.argv[1], "rb").read()
nz = next(i for i in range(0x40, len(d)) if d[i])
print("first nonzero after header:", hex(nz))
for i in range(nz, nz + 0x100, 0x20): print("%06x %s" % (i, d[i:i+0x20].hex()))
for pat in ["031f0003", "0003031f", "1f030300", "c8f109a19cb2e0", "e0b29ca109f1c8", "02690003", "00480001"]:
    b = bytes.fromhex(pat)
    locs = [m.start() for m in re.finditer(re.escape(b), d)]
    print(pat, len(locs), [hex(x) for x in locs[:6]])
    for x in locs[:2]:
        print("     ", d[x-16:x+32].hex())
