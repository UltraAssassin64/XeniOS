import os, sys, struct, json, re, collections

ROOT = sys.argv[1]
OUT = sys.argv[2]
TERMS = ["avatar", "Avatar", "AvatarAssetPack", "avatareditor", "xam.xex", "dash.xex",
         "skeleton", ".xan", ".bin", "animation", "carry", "nxeart", "signin", "bootanim"]

def be32(b, o): return struct.unpack_from(">I", b, o)[0]
def be16(b, o): return struct.unpack_from(">H", b, o)[0]
def le24(b, o): return b[o] | (b[o+1] << 8) | (b[o+2] << 16)
def be24(b, o): return (b[o] << 16) | (b[o+1] << 8) | b[o+2]

def search(data):
    hits = {}
    for t in TERMS:
        a = t.encode()
        n = data.count(a)
        u_be = data.count(t.encode("utf-16-be"))
        u_le = data.count(t.encode("utf-16-le"))
        if n or u_be or u_le:
            hits[t] = (n, u_be, u_le)
    return hits

def context_strings(data, term, maxn=12):
    out = []
    for m in re.finditer(re.escape(term.encode()), data):
        s = m.start(); e = m.end()
        while s > 0 and 0x20 <= data[s-1] < 0x7f and m.start() - s < 80: s -= 1
        while e < len(data) and 0x20 <= data[e] < 0x7f and e - m.end() < 80: e += 1
        txt = data[s:e].decode("ascii", "replace")
        if txt not in out: out.append(txt)
        if len(out) >= maxn: break
    return out

def parse_xex(d):
    r = {}
    r["module_flags"] = hex(be32(d, 4))
    pe_off = be32(d, 8); sec_off = be32(d, 0x10); n = be32(d, 0x14)
    r["pe_offset"] = hex(pe_off)
    for i in range(n):
        k = be32(d, 0x18 + i*8); v = be32(d, 0x18 + i*8 + 4)
        if k == 0x3FF:
            r["encryption"] = {0: "none", 1: "normal(AES)"}.get(be16(d, v+4), be16(d, v+4))
            r["compression"] = {0: "none", 1: "basic(zero-fill)", 2: "normal(LZX)", 3: "delta"}.get(be16(d, v+6), be16(d, v+6))
        elif k == 0x183FF:
            ln = be32(d, v); r["original_name"] = d[v+4:v+ln].split(b"\0")[0].decode("ascii", "replace")
        elif k == 0x40006:
            r["title_id"] = "%08X" % be32(d, v+0xC); r["media_id"] = "%08X" % be32(d, v)
            r["version"] = "%08X" % be32(d, v+4)
        elif k == 0x2FF:
            ln = be32(d, v); res = []
            for j in range((ln-4)//16):
                o = v+4+j*16
                name = d[o:o+8].split(b"\0")[0].decode("ascii", "replace")
                res.append((name, hex(be32(d, o+8)), be32(d, o+12)))
            r["resources"] = res
        elif k == 0x10001 or k == 0x10100:
            pass
    return r

class Stfs:
    def __init__(self, d):
        self.d = d
        self.magic = d[:4].decode("ascii", "replace")
        self.header_size = be32(d, 0x340)
        self.content_type = be32(d, 0x344)
        self.title_id = be32(d, 0x360)
        self.display_name = d[0x411:0x411+0x80].decode("utf-16-be", "replace").split("\0")[0]
        self.descriptor_type = be32(d, 0x3A9)
        self.block_sep = d[0x37B]
        self.ft_count = struct.unpack_from("<H", d, 0x37C)[0]
        self.ft_block = le24(d, 0x37E)
        self.total_blocks = be32(d, 0x395)
        self.sex = (~self.block_sep) & 1
        self.step0 = 0xAB if self.sex == 0 else 0xAC
        self.first_hash = (self.header_size + 0xFFF) & 0xFFFFF000

    def backing(self, b):
        s = self.sex
        r = (((b + 0xAA) // 0xAA) << s) + b
        if b < 0xAA: return r
        if b < 0x70E4: return r + (((b + 0x70E4) // 0x70E4) << s)
        return (1 << s) + r + (((b + 0x70E4) // 0x70E4) << s)

    def addr(self, b): return (self.backing(b) << 12) + self.first_hash

    def l0hash(self, b):
        if b < 0xAA: n = 0
        else:
            n = (b // 0xAA) * self.step0 + (((b // 0x70E4) + 1) << self.sex)
            if b // 0x70E4: n += (1 << self.sex)
        a = (n << 12) + self.first_hash + (b % 0xAA) * 0x18
        if self.sex == 1:  # two copies of hash tables; pick active one per block_sep bit 1
            a += ((self.block_sep & 2) << 0xB)
        return a

    def next_block(self, b):
        a = self.l0hash(b)
        return be24(self.d, a + 0x15)

    def read_chain(self, start, count, consecutive):
        out = bytearray(); b = start
        for i in range(count):
            a = self.addr(b)
            out += self.d[a:a+0x1000]
            b = b + 1 if consecutive else self.next_block(b)
        return bytes(out)

    def files(self):
        ft = self.read_chain(self.ft_block, self.ft_count, False)
        ents = []
        for i in range(len(ft)//0x40):
            e = ft[i*0x40:(i+1)*0x40]
            if e[0] == 0: continue
            fl = e[0x28]; nl = fl & 0x3F
            ents.append(dict(name=e[:nl].decode("ascii", "replace"), dir=bool(fl & 0x80), cons=bool(fl & 0x40),
                             blocks=le24(e, 0x29), start=le24(e, 0x2F), parent=struct.unpack_from(">h", e, 0x32)[0],
                             size=be32(e, 0x34)))
        def path(i):
            p = []; j = i
            while j != -1 and 0 <= j < len(ents) and len(p) < 20:
                p.append(ents[j]["name"]); j = ents[j]["parent"]
            return "/".join(reversed(p))
        for i, e in enumerate(ents): e["path"] = path(i)
        return ents

    def read_file(self, e):
        return self.read_chain(e["start"], e["blocks"], e["cons"])[:e["size"]]

report = collections.OrderedDict()
term_hits = collections.defaultdict(list)
extract_dir = os.path.join(OUT, "stfs_extract")
for fn in sorted(os.listdir(ROOT)):
    p = os.path.join(ROOT, fn)
    with open(p, "rb") as f: d = f.read()
    info = {"size": len(d), "magic_hex": d[:16].hex(), "magic_ascii": "".join(chr(c) if 32 <= c < 127 else "." for c in d[:16])}
    m4 = d[:4]
    if m4 == b"XEX2":
        info["kind"] = "XEX2"; info["xex"] = parse_xex(d)
    elif m4 in (b"CON ", b"LIVE", b"PIRS"):
        s = Stfs(d); info["kind"] = "STFS " + s.magic
        info["content_type"] = "%08X" % s.content_type; info["title_id"] = "%08X" % s.title_id
        info["display_name"] = s.display_name; info["descriptor_type"] = s.descriptor_type
        info["block_sep"] = s.block_sep; info["ft"] = (s.ft_block, s.ft_count)
        try:
            ents = s.files(); info["files"] = []
            for e in ents:
                info["files"].append((e["path"] + ("/" if e["dir"] else ""), e["size"]))
                if e["dir"]: continue
                fd = s.read_file(e)
                op = os.path.join(extract_dir, fn, *e["path"].split("/"))
                os.makedirs(os.path.dirname(op), exist_ok=True)
                with open(op, "wb") as of: of.write(fd)
                h = search(fd)
                for t, v in h.items(): term_hits[t].append((fn + "::" + e["path"], v))
        except Exception as ex:
            info["stfs_error"] = repr(ex)
    elif m4 == b"XUIZ":
        info["kind"] = "XUIZ (XUI package)"
    else:
        info["kind"] = "other"
    h = search(d)
    for t, v in h.items(): term_hits[t].append((fn, v))
    info["hits"] = h
    report[fn] = info

with open(os.path.join(OUT, "report.json"), "w") as f:
    json.dump({"files": report, "term_hits": term_hits}, f, indent=1)
print("done")
