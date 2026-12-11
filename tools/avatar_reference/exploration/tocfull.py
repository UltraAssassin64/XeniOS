"""Parse AvatarAssetPack*.toc (framing: header 0x28, records 0x10C)."""
import sys, struct, csv, re

def u16str(d, off):
    end = off
    while end + 1 < len(d) and (d[end] or d[end+1]): end += 2
    return d[off:end].decode("utf-16-be", "replace")

def parse(path):
    d = open(path, "rb").read()
    count = struct.unpack_from(">I", d, 0x1C)[0]
    hdr = 0x28; stride = 0x10C
    recs = []
    for i in range(count):
        o = hdr + i * stride
        if o + stride > len(d): break
        off, size, mask = struct.unpack_from(">III", d, o)
        flags = d[o+0xC:o+0xF].hex()
        a0 = struct.unpack_from(">I", d, o+0xA0)[0]
        a4 = d[o+0xA4]
        aid = d[o+0xA8:o+0xB8]
        names = struct.unpack_from(">18I", d, o+0xC4)
        recs.append(dict(index=i, rec_off=o, strb_off=off, size=size, mask=mask, flags=flags,
                         f_a0=a0, f_a4=a4, asset_id=aid.hex() if any(aid) else "",
                         is_strb=d[off:off+4] == b"STRB" if off + 4 <= len(d) else False,
                         name0=u16str(d, names[0]) if names[0] < len(d) else "?",
                         names=names))
    return d, count, recs

if __name__ == "__main__":
    d, count, recs = parse(sys.argv[1])
    print("count field", count, "parsed", len(recs))
    for r in recs[:4] + recs[40:46] + recs[-4:]:
        print(r["index"], hex(r["strb_off"]), r["size"], hex(r["mask"]), r["flags"], hex(r["f_a0"]), r["f_a4"], r["asset_id"], r["is_strb"], r["name0"], [u16str(d, n)[:20] for n in r["names"][:4]])
