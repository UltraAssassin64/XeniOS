import sys, struct, math

def reader(d, bitpos):
    st = {"p": bitpos}
    def read(n):
        p = st["p"]
        v = int.from_bytes(d[p >> 3:(p >> 3) + 10], "little") >> (p & 7)
        st["p"] = p + n
        return v & ((1 << n) - 1)
    return read, st

def table(b):
    read, st = reader(b, 0x78 * 8)
    ch = []
    for k in range(213):
        tol = struct.unpack("<f", struct.pack("<I", read(32)))[0]
        base = [struct.unpack("<f", struct.pack("<I", read(32)))[0] for _ in range(3)]
        w = [read(6) for _ in range(3)]
        ch.append(dict(bone=k // 3, kind="TRS"[k % 3], tol=tol, base=base, w=w))
    return ch, st["p"]

def raw_samples(b, layout):
    ch, p0 = table(b)
    frames = struct.unpack_from("<I", b, 0x48)[0]
    read, st = reader(b, p0)
    q = {}
    comps = [(ci, a) for ci, c in enumerate(ch) for a in range(3) if c["w"][a]]
    if layout == "frame":
        for f in range(frames):
            for ci, a in comps: q.setdefault((ci, a), []).append(read(ch[ci]["w"][a]))
    elif layout == "channel":
        for ci, a in comps:
            q[(ci, a)] = [read(ch[ci]["w"][a]) for _ in range(frames)]
    return ch, frames, q

def tv(q, ch):
    s = 0
    for (ci, a), v in q.items():
        w = ch[ci]["w"][a]
        s += sum(abs(v[i+1] - v[i]) for i in range(len(v) - 1)) / (1 << w)
    return s

if __name__ == "__main__":
    b = open(sys.argv[1], "rb").read()
    for lay in ("frame", "channel"):
        ch, frames, q = raw_samples(b, lay)
        print(lay, "normalised total variation:", round(tv(q, ch), 2))
    ch, frames, q = raw_samples(b, "frame")
    for (ci, a), v in list(q.items())[:6]:
        c = ch[ci]
        print("bone", c["bone"], c["kind"], "axis", a, "w", c["w"][a], "base %.5f" % c["base"][a], "q[:12]", v[:12])
