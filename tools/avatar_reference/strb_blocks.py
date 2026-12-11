"""STRB container block walker (from dash FUN_92769d68 / FUN_9276a0e8 / FUN_9276a268).
Header: 'STRB', u8 version, u8 flag, GUID[16] @6, u8 typeSize @0x16, u8 lenSize @0x17, (v1) u8 align @0x1A.
Blocks: [type(typeSize) size(lenSize) count(lenSize)] padded to align, then data (size*count?) padded to align."""
import sys, struct
def walk(b, verbose=True):
    ver, flag = b[4], b[5]
    ts, ls = b[0x16], b[0x17]
    align = b[0x1A] if ver == 1 else 1
    hdr_end = 0x1D if ver == 1 else 0x19
    p = (hdr_end + align - 1) & ~(align - 1)
    hs = (ts + 2 * ls + align - 1) & ~(align - 1)
    rd = (lambda o, n: int.from_bytes(b[o:o + n], "big")) if flag == 0 else (lambda o, n: int.from_bytes(b[o:o + n], "little"))
    blocks = []
    while p + hs <= len(b):
        t = rd(p, ts); size = rd(p + ts, ls); cnt = rd(p + ts + ls, ls)
        data = p + hs
        blocks.append((p, t, size, cnt, data))
        if verbose: print("  @%06x type=%3d size=%7d count=%5d data@%06x  %s" % (p, t, size, cnt, data, b[data:data + 24].hex(" ")))
        p = data + ((size + align - 1) & ~(align - 1))
    if verbose: print("  end", hex(p), "file", hex(len(b)))
    return blocks
if __name__ == "__main__":
    for fn in sys.argv[1:]:
        b = open(fn, "rb").read(); print(fn.split("\\")[-1], len(b)); walk(b)
