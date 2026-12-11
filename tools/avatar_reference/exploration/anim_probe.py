import sys, os, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_heads import clips
K = {"A:0244ed36": bytes.fromhex("0244ed36"), "B:0810b5db": bytes.fromhex("0810b5db"),
     "C:2040d46e": bytes.fromhex("2040d46e"), "D:800051bb": bytes.fromhex("800051bb")}
for n, b in clips():
    if b[0x2E:0x2F] != b"\x04" or b[0x3C:0x3E] != b"\x01\x00": continue
    frames, fps, bones = struct.unpack_from("<IfI", b, 0x48)
    offs = struct.unpack_from("<4I", b, 0x60); f2, b2 = struct.unpack_from("<II", b, 0x70)
    cnt = {k: b.count(v) for k, v in K.items()}
    # count A occurrences before first section offset
    data_end = min(offs)
    cA = b[:data_end].count(K["A:0244ed36"])
    print("%-32s frames=%4d fps=%5.2f bones=%d/%d f2=%d offs=%s cnt=%s A_in_main=%d" % (
        n[:32], frames, fps, bones, b2, f2, [hex(o) for o in offs], list(cnt.values()), cA))
