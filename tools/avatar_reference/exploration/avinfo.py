import sys, struct, os
g = open(sys.argv[1], "rb").read(); out = sys.argv[2]
ver, tlen, tcnt, flen, fcnt = struct.unpack_from(">IIIII", g, 4)
base = 0x18 + tlen * 0x12 + flen * 8
man = b""
for i in range(tcnt):
    ns, eid, off, ln = struct.unpack_from(">HQII", g, 0x18 + i * 0x12)
    if ns == 3 and eid in (0x63E80044, 0x63E80051):
        blob = g[base+off: base+off+ln]
        dl = struct.unpack_from(">I", blob, 0x10)[0]
        print("setting %08X entry_len=%d payload_len=%d" % (eid, ln, dl))
        print("  entry first 64:", blob[:64].hex())
        p = blob[0x18:0x18+dl]
        open(os.path.join(out, "setting_%08X.bin" % eid), "wb").write(p)
        if eid == 0x63E80044: man = p + man
        else: man = man + p
open(os.path.join(out, "avatar_manifest.bin"), "wb").write(man)
print("combined", len(man))
for i in range(0, len(man), 16):
    print("%04x %s" % (i, man[i:i+16].hex()))
