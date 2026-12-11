import sys, struct, subprocess
d = open(sys.argv[1], "rb").read(); B = 0x92000000
# pdata: pairs (start, flags) where length = ((flags>>8)&0x3fffff)*4
def find_start(a):
    best = None
    k = 0
    o = d.find(struct.pack(">I", 0x9275dbd0))
    # walk the pdata table around o
    lo = o
    while lo > 8 and (struct.unpack_from(">I", d, lo - 8)[0] >> 24) == 0x92: lo -= 8
    hi = o
    while hi + 8 < len(d) and (struct.unpack_from(">I", d, hi + 8)[0] >> 24) == 0x92: hi += 8
    for p in range(lo, hi + 8, 8):
        st, fl = struct.unpack_from(">II", d, p); ln = ((fl >> 8) & 0x3fffff) * 4
        if st <= a < st + ln: return st, ln
for a in sys.argv[2:]:
    print(a, [hex(x) for x in (find_start(int(a, 16)) or ())])
