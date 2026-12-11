import zipfile, zlib, os, sys
z = zipfile.ZipFile(sys.argv[1]); root = sys.argv[2]
zf = {i.filename.split("/", 1)[1]: i for i in z.infolist() if not i.is_dir() and "/" in i.filename}
disk = set(os.listdir(root))
same = diff = 0; diffs = []
for n, i in zf.items():
    p = os.path.join(root, n)
    if not os.path.exists(p): diffs.append("missing on disk: " + n); continue
    crc = 0
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""): crc = zlib.crc32(chunk, crc)
    if crc == i.CRC and os.path.getsize(p) == i.file_size: same += 1
    else: diff += 1; diffs.append("differs: " + n)
print("zip files", len(zf), "disk files", len(disk), "identical", same, "different", diff)
print("only on disk:", sorted(disk - set(zf))[:20])
print("\n".join(diffs[:20]))
print("top-level entries:", sorted({i.filename.split("/")[0] for i in z.infolist()}))
