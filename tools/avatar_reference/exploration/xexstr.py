import sys, os, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xexmap import load
d, hdrs, img, base, isz = load(sys.argv[1])
for a in sys.argv[2:]:
    va = int(a, 16); o = va - base
    seg = img[o-0x180:o+0x180]
    print("== around 0x%08X" % va)
    for m in re.finditer(rb"[\x20-\x7e]{4,}", seg):
        print("   0x%08X %s" % (va - 0x180 + m.start(), m.group().decode()[:100]))
