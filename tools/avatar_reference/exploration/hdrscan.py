"""Read-only: print magic, STFS content type, title id and display name for given files (first 64 KB only)."""
import sys, os, struct
for p in sys.argv[1:]:
    with open(p, "rb") as f: h = f.read(0x10000)
    m = h[:4]
    line = "%-60s %10d %r" % (os.path.basename(p)[:60], os.path.getsize(p), m)
    if m in (b"CON ", b"LIVE", b"PIRS"):
        ct = struct.unpack_from(">I", h, 0x344)[0]; tid = struct.unpack_from(">I", h, 0x360)[0]
        name = h[0x411:0x411 + 0x80].decode("utf-16-be", "ignore").split("\x00")[0]
        line += " type=%08X title=%08X name=%s" % (ct, tid, name)
    print(line)
