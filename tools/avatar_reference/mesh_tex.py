"""Textures embedded in avatar mesh assets (FUN_9275dbd0 tail loop -> FUN_92759848).
Record: u32 dest offset, u32 dest size, then 0x21-byte bit-packed header:
  u32 D3DFORMAT (Xbox 360, e.g. 0x1A200054 = tiled DXT4/5, 0x1A200052 = DXT1), u32 width, u32 height, u32 buffer size,
  u32 face/slice stride, u32 count, 1-bit 'empty', 1-bit 'needs tiling', u32 row bytes, u32 rows; then rows*rowbytes per slice.
File data is linear (rows of 4x4 blocks); DXT colour words are big-endian (swap 16-bit words)."""
import sys, os, struct, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mesh_dec import BitBuf, mesh_payload
from mesh_obj import decode_mesh, decode_all

FMT = {0x52: ("DXT1", 8), 0x53: ("DXT2/3", 16), 0x54: ("DXT4/5", 16), 0x86: ("A8R8G8B8", 4), 0x71: ("DXN", 16)}

def tiled_offset(x, y, w, bpb):
    aw = (w + 31) & ~31
    lb = (bpb >> 2) + ((bpb >> 1) >> (bpb >> 2))
    macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (lb + 7)
    micro = ((x & 7) + ((y & 6) << 2)) << lb
    off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4)
    return ((((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb)

def read_textures(u, pos, count):
    out = []
    for i in range(count):
        doff, dsize = struct.unpack_from("<II", u, pos)
        h = BitBuf(u[pos + 8:pos + 8 + 0x21])
        fmt, w, hgt, bufsz, stride, n = (h.get(32 * k, 32) for k in range(6))
        empty, tile = h.get(0xc0, 1), h.get(0xc1, 1)
        rowb, rows = h.get(0xc2, 32), h.get(0xe2, 32)
        p = pos + 8 + 0x21
        slices = []
        for sidx in range(0 if empty else n):          # empty=1: buffer is zero-filled at runtime, no data stored
            slices.append(u[p:p + rowb * rows]); p += rowb * rows
        out.append(dict(dest_off=doff, dest_size=dsize, fmt=fmt, width=w, height=hgt, bufsize=bufsz, stride=stride,
                        count=n, empty=empty, tile_flag=tile, row_bytes=rowb, rows=rows, data=slices))
        pos = p
    return out, pos

def swap16(b): return bytes(x for i in range(0, len(b) - 1, 2) for x in (b[i + 1], b[i]))

def untile(t, raw):
    name, bpb = FMT.get(t["fmt"] & 0xff, ("?", 16))
    bw, bh = max(1, t["width"] // 4), max(1, t["height"] // 4)
    # File data is always linear: LIN_ formats (no 0x100 bit) are copied row by row; tiled formats (0x100, e.g.
    # 0x1A200152 = DXT1) carry tile_flag=1 and the runtime tiles them with XGTileSurface (PTR_FUN_9295a548).
    return raw[:bw * bh * bpb], bw, bh, bpb
    pitch = ((bw + 31) & ~31) * bpb
    buf = bytearray(max(t["bufsize"], pitch * t["rows"]))
    for r in range(t["rows"]): buf[r * pitch:r * pitch + t["row_bytes"]] = raw[r * t["row_bytes"]:(r + 1) * t["row_bytes"]]
    lin = bytearray(bw * bh * bpb)
    for y in range(bh):
        for x in range(bw):
            o = tiled_offset(x, y, bw, bpb) * bpb
            lin[(y * bw + x) * bpb:(y * bw + x + 1) * bpb] = buf[o:o + bpb]
    return bytes(lin), bw, bh, bpb

def rgb565(c): return (((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31)

def dxt_decode(lin, bw, bh, bpb):
    W, H = bw * 4, bh * 4; px = [[(0, 0, 0, 255)] * W for _ in range(H)]
    for by in range(bh):
        for bx in range(bw):
            blk = lin[(by * bw + bx) * bpb:(by * bw + bx + 1) * bpb]
            alpha = [255] * 16
            if bpb == 16:
                a0, a1 = blk[0], blk[1]; bits = int.from_bytes(blk[2:8], "little")
                pal = [a0, a1] + ([((6 - k) * a0 + k * a1) // 7 for k in range(1, 7)] if a0 > a1 else [((5 - k) * a0 + k * a1) // 5 for k in range(1, 5)] + [0, 255])
                alpha = [pal[(bits >> (3 * i)) & 7] for i in range(16)]
                cb = blk[8:]
            else: cb = blk
            c0, c1 = struct.unpack_from("<HH", cb, 0); idx = struct.unpack_from("<I", cb, 4)[0]
            p0, p1 = rgb565(c0), rgb565(c1)
            if c0 > c1 or bpb == 16:
                pal = [p0, p1, tuple((2 * a + b) // 3 for a, b in zip(p0, p1)), tuple((a + 2 * b) // 3 for a, b in zip(p0, p1))]
            else:
                pal = [p0, p1, tuple((a + b) // 2 for a, b in zip(p0, p1)), (0, 0, 0)]
            for i in range(16):
                px[by * 4 + i // 4][bx * 4 + i % 4] = pal[(idx >> (2 * i)) & 3] + (alpha[i],)
    return W, H, px

def write_png(fn, W, H, px):
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in px)
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(fn, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))

if __name__ == "__main__":
    out = sys.argv[1]; os.makedirs(out, exist_ok=True)
    for fn in sys.argv[2:]:
        u = mesh_payload(open(fn, "rb").read())
        H, subs, iend = decode_all(u)
        texs, end = read_textures(u, iend, H[6])
        name = os.path.basename(fn)[:-5]
        print("==", name, "textures", len(texs), "end @%x of %x" % (end, len(u)))
        for k, t in enumerate(texs):
            print("   tex%d fmt=%08X %dx%d buf=%#x slices=%d empty=%d tileflag=%d rows=%dx%d dest_off=%#x" % (
                k, t["fmt"], t["width"], t["height"], t["bufsize"], t["count"], t["empty"], t["tile_flag"], t["rows"], t["row_bytes"], t["dest_off"]))
            if t["empty"] or (t["fmt"] & 0xff) not in (0x52, 0x54): continue
            for si, raw in enumerate(t["data"]):
                lin, bw, bh, bpb = untile(t, swap16(raw))
                W, Hh, px = dxt_decode(lin, bw, bh, bpb)
                write_png(os.path.join(out, "%s_tex%d_%d.png" % (name, k, si)), W, Hh, px)
