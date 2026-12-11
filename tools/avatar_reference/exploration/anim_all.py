import sys, os, struct, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_heads import clips
from anim_sample import decode, qexp
ok = 0; tot = 0
for name, b in clips():
    if b[0x3C:0x3E] != b"\x01\x00": continue
    tot += 1
    try:
        r = decode(b)
    except Exception as e:
        print("%-34s ERROR %s" % (name[:34], e)); continue
    s0 = struct.unpack_from("<I", b, 0x60)[0] + 0x70
    worst = 1.0
    for bi in range(r["bones"]):
        prev = None
        for fr in r["data"]:
            q = qexp(fr[bi][1])
            if prev: worst = min(worst, abs(sum(a * c for a, c in zip(q, prev))))
            prev = q
    good = r["end_byte"] == s0 and worst > 0.8
    ok += good
    print("%-34s frames=%4d fps=%5.2f end==S0:%s min|dot|=%.3f %s" % (name[:34], r["frames"], r["fps"], r["end_byte"] == s0, worst, "" if good else "<-- check"))
print("clean", ok, "of", tot)
