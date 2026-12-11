"""Map a basic-compressed, unencrypted XEX2 to its PE image; find xrefs to strings (PPC lis/addi|ori)."""
import sys, struct, re, os

def be32(b, o): return struct.unpack_from(">I", b, o)[0]

def load(path):
    d = open(path, "rb").read()
    pe_off = be32(d, 8); sec = be32(d, 0x10); n = be32(d, 0x14)
    hdrs = {}
    for i in range(n):
        k, v = struct.unpack_from(">II", d, 0x18 + i*8); hdrs[k] = v
    image_size = be32(d, sec + 4)
    load_addr = be32(d, sec + 0x110)
    ffi = hdrs[0x3FF]; info_size = be32(d, ffi); enc, comp = struct.unpack_from(">HH", d, ffi + 4)
    assert enc == 0, "encrypted"
    img = bytearray()
    if comp == 1:
        src = pe_off
        for j in range((info_size - 8) // 8):
            ds, zs = struct.unpack_from(">II", d, ffi + 8 + j*8)
            img += d[src:src+ds] + b"\0" * zs; src += ds
    elif comp == 0:
        img += d[pe_off:]
    else:
        raise SystemExit("compression %d not handled here" % comp)
    return d, hdrs, bytes(img), load_addr, image_size

def imports(d, hdrs):
    if 0x103FF not in hdrs: return []
    o = hdrs[0x103FF]; size, strsize, nlib = struct.unpack_from(">III", d, o)
    names = d[o+12:o+12+strsize].split(b"\0")
    return [x.decode() for x in names if x]

def sections(img):
    e = struct.unpack_from("<I", img, 0x3C)[0]
    nsec = struct.unpack_from("<H", img, e + 6)[0]; opt = struct.unpack_from("<H", img, e + 0x14)[0]
    out = []
    for i in range(nsec):
        s = e + 0x18 + opt + i * 0x28
        name = img[s:s+8].rstrip(b"\0").decode(); vsz, va, rsz, rptr = struct.unpack_from("<IIII", img, s + 8)
        flags = struct.unpack_from("<I", img, s + 0x24)[0]
        out.append((name, va, vsz, flags))
    return out

def xrefs(img, base, target, code_ranges):
    hi = (target + 0x8000) >> 16 & 0xFFFF; lo = target & 0xFFFF
    hi_raw = target >> 16
    found = []
    for (a, z) in code_ranges:
        for off in range(a, min(z, len(img)) - 4, 4):
            ins = be32(img, off)
            if ins >> 26 == 15 and (ins & 0x1F0000) == 0 and (ins & 0xFFFF) in (hi, hi_raw):  # lis rD, hi
                rd = (ins >> 21) & 31
                for k in range(1, 12):
                    o2 = off + k*4
                    if o2 + 4 > len(img): break
                    i2 = be32(img, o2); op = i2 >> 26
                    if op in (14, 24, 32, 34, 36) and ((i2 >> 16) & 31) == rd and (i2 & 0xFFFF) == (lo if op != 24 else target & 0xFFFF):
                        if (op == 14 and (ins & 0xFFFF) == hi) or (op == 24 and (ins & 0xFFFF) == hi_raw) or op in (32, 34, 36):
                            found.append(base + off); break
    return found

def func_start(img, off):
    # walk back to a likely prologue: mflr r12 (7D8802A6) or after blr (4E800020)
    o = off
    while o > 0 and off - o < 0x4000:
        ins = be32(img, o)
        if ins == 0x7D8802A6: return o
        if ins == 0x4E800020: return o + 4
        o -= 4
    return None

if __name__ == "__main__":
    path = sys.argv[1]; pats = sys.argv[2:]
    d, hdrs, img, base, isz = load(path)
    print(os.path.basename(path), "load_addr 0x%08X image 0x%X mapped 0x%X" % (base, isz, len(img)))
    secs = sections(img)
    for s in secs: print("  section %-8s va=0x%08X size=0x%X flags=%08X" % (s[0], base + s[1], s[2], s[3]))
    print("  import libraries:", imports(d, hdrs))
    code = [(s[1], s[1] + s[2]) for s in secs if s[3] & 0x20000000]
    for p in pats:
        for m in re.finditer(re.escape(p.encode()), img):
            va = base + m.start()
            refs = xrefs(img, base, va, code)
            print("  string %r @0x%08X xrefs: %s" % (p, va, ["0x%08X" % r for r in refs[:8]]))
            for r in refs[:4]:
                fs = func_start(img, r - base)
                print("     ref 0x%08X in function starting ~0x%08X" % (r, base + fs if fs is not None else 0))
