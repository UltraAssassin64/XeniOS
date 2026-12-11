import sys, struct
b = open(sys.argv[1], "rb").read()
A = bytes.fromhex("0244ed36"); B = bytes.fromhex("0810b5db"); C = bytes.fromhex("2040d46e"); D = bytes.fromhex("800051bb")
end = min(struct.unpack_from("<4I", b, 0x60))
pos = []; j = b.find(A, 0x70)
while j != -1 and j < end: pos.append(j); j = b.find(A, j + 1)
pos.append(end)
for i in range(min(len(pos) - 1, 60)):
    seg = b[pos[i]:pos[i+1]]
    rel = {k: seg.find(v) for k, v in (("B", B), ("C", C), ("D", D))}
    print("%2d @%05x len=%5d B%+d C%+d D%+d  %s" % (i, pos[i], len(seg), rel["B"], rel["C"], rel["D"], seg[:48].hex()))
