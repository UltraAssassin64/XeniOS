"""AvatarAssetPack(.toc) parser - stdlib only.
Header: 0x00 GUID[16], 0x10 namespace[8] (01c8f109a19cb2e0), 0x18 u32 version (1=Legacy, 2=main),
0x1C u32 record_count, 0x20 u32 ?, v2 only: +u32 language count (0x12) -> header 0x20 (v1) / 0x28 (v2).
Record (v2 0x10C, v1 0xF8), big endian:
 +00 u32 strb_offset (absolute in .toc; 0 = none)   +04 u32 size
 +08 u32 component mask                             +0C u8[3] flags (b2==02 -> data-only record)
 +A0 u32 sort/subcategory                           +A4 u8 has_id
 +A8 u8[16] asset id  (IIII TTTT | 01/c1 c8f109a19cb2e0 | mask)
 +C4 (v2) / +B0? (v1) u32[langs] UTF-16BE name offsets (slot 0 = English)
"""
import sys, struct, csv, os, collections

def u16str(d, off):
    if off == 0 or off >= len(d): return ""
    end = off
    while end + 1 < len(d) and (d[end] or d[end+1]): end += 2
    return d[off:end].decode("utf-16-be", "replace")

def parse(path):
    d = open(path, "rb").read()
    ver, count = struct.unpack_from(">II", d, 0x18)
    if ver >= 2:
        langs = struct.unpack_from(">I", d, 0x28)[0]; hdr = 0x28; stride = 0x10C
    else:
        langs = 13; hdr = 0x20; stride = 0xF8
    name_off = stride - 4 * langs
    recs = []
    for i in range(count):
        o = hdr + i * stride
        off, size, mask = struct.unpack_from(">III", d, o)
        if i == 0 and ver >= 2: off = 0  # first record overlaps the language-count field
        names = struct.unpack_from(">%dI" % langs, d, o + name_off)
        aid = d[o+0xA8:o+0xB8] if stride == 0x10C else d[o+0xA8-0x14+0x14:o+0xB8]
        recs.append(dict(index=i, rec_off=o, strb_off=off, size=size, mask=mask,
                         flags=d[o+0xC:o+0xF].hex(), f_a0=struct.unpack_from(">I", d, o+0xA0)[0],
                         has_id=d[o+0xA4], asset_id=aid.hex() if any(aid) else "",
                         name=u16str(d, names[0]), data_only=(names[0] == 0)))
    # attach blob of a preceding data-only record to a blob-less item
    for i, r in enumerate(recs):
        r["blob_from"] = r["index"] if r["strb_off"] else ""
        if not r["data_only"] and not r["strb_off"] and i > 0 and recs[i-1]["data_only"] and recs[i-1]["strb_off"]:
            r["blob_from"] = i - 1
    return d, ver, count, langs, recs

def main(path, out):
    d, ver, count, langs, recs = parse(path)
    with open(out, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["index", "kind", "english_name", "asset_id", "item_no", "item_type", "component_mask", "flags3",
                    "subcat_a0", "has_id", "strb_offset", "size", "blob_record"])
        for r in recs:
            aid = r["asset_id"]
            kind = "data" if r["data_only"] else "item"
            w.writerow([r["index"], kind, r["name"], aid, aid[:4], aid[4:8], "0x%X" % r["mask"], r["flags"],
                        "0x%X" % r["f_a0"], r["has_id"], "0x%X" % r["strb_off"] if r["strb_off"] else "", r["size"] or "", r["blob_from"]])
    items = [r for r in recs if not r["data_only"]]
    print(os.path.basename(path), "ver", ver, "records", count, "langs", langs,
          "items", len(items), "data-only", len(recs) - len(items),
          "items with id", sum(1 for r in items if r["asset_id"]),
          "items w/o blob", sum(1 for r in items if r["blob_from"] == ""),
          "blobs STRB ok", sum(1 for r in recs if r["strb_off"] and d[r["strb_off"]:r["strb_off"]+4] == b"STRB"),
          "blobs", sum(1 for r in recs if r["strb_off"]))
    noid = [r for r in items if not r["asset_id"]]
    print("  id-less items by mask:", collections.Counter("0x%X" % r["mask"] for r in noid).most_common(12))
    print("  id-less samples:", [(r["index"], r["name"][:28], "0x%X" % r["f_a0"]) for r in noid if r["mask"] != 0x400000][:12])
    return recs

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
