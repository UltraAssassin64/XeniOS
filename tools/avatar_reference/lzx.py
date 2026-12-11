"""Minimal pure-Python LZX decoder (libmspack lzxd semantics, no reset interval, no delta)."""
import struct

EXTRA_BITS = []
POSITION_BASE = []
_j = 0
for _i in range(0, 52, 2):
    EXTRA_BITS += [_j, _j]
    if _i != 0 and _j < 17: _j += 1
_j = 0
for _i in range(52):
    POSITION_BASE.append(_j); _j += 1 << EXTRA_BITS[_i]
SLOTS = {15: 30, 16: 32, 17: 34, 18: 36, 19: 38, 20: 42, 21: 50}

class LZXError(Exception): pass

def build_table(lens, nsyms):
    maxlen = max(lens[:nsyms]) if nsyms else 0
    if maxlen == 0: return None, 0
    table = [None] * (1 << maxlen)
    code = 0
    for L in range(1, maxlen + 1):
        for s in range(nsyms):
            if lens[s] == L:
                fill = 1 << (maxlen - L)
                start = code << (maxlen - L)
                if start + fill > len(table): raise LZXError("over-subscribed tree")
                entry = (s, L)
                for k in range(start, start + fill): table[k] = entry
                code += 1
        code <<= 1
    return table, maxlen

class Bits:
    def __init__(self, data):
        self.d = data; self.p = 0; self.buf = 0; self.n = 0
    def ensure(self, k):
        while self.n < k:
            if self.p + 1 < len(self.d): w = self.d[self.p] | (self.d[self.p + 1] << 8)
            else: w = 0
            self.p += 2; self.buf = (self.buf << 16) | w; self.n += 16
    def peek(self, k):
        self.ensure(k); return (self.buf >> (self.n - k)) & ((1 << k) - 1)
    def remove(self, k):
        self.n -= k; self.buf &= (1 << self.n) - 1
    def read(self, k):
        if k == 0: return 0
        v = self.peek(k); self.remove(k); return v
    def sym(self, tbl):
        table, maxlen = tbl
        if table is None: raise LZXError("empty tree used")
        e = table[self.peek(maxlen)]
        if e is None: raise LZXError("bad huffman code")
        self.remove(e[1]); return e[0]

def decompress(data, out_len, window_bits):
    slots = SLOTS[window_bits]
    main_n = 256 + slots * 8
    main_lens = [0] * main_n; len_lens = [0] * 249
    out = bytearray(); b = Bits(data)
    R = [1, 1, 1]
    # intel header
    intel = b.read(1)
    if intel: b.read(16); b.read(16)
    block_type = 0; block_rem = 0; block_len = 0
    main_t = len_t = al_t = None
    frame_end = min(32768, out_len)
    def read_lengths(lens, first, last):
        pl = [b.read(4) for _ in range(20)]
        pt = build_table(pl, 20)
        x = first
        while x < last:
            z = b.sym(pt)
            if z == 17:
                y = b.read(4) + 4
                for _ in range(y):
                    if x < last: lens[x] = 0; x += 1
            elif z == 18:
                y = b.read(5) + 20
                for _ in range(y):
                    if x < last: lens[x] = 0; x += 1
            elif z == 19:
                y = b.read(1) + 4
                z = b.sym(pt); z = lens[x] - z
                if z < 0: z += 17
                for _ in range(y):
                    if x < last: lens[x] = z; x += 1
            else:
                z = lens[x] - z
                if z < 0: z += 17
                lens[x] = z; x += 1
    while len(out) < out_len:
        if block_rem <= 0:
            if block_type == 3 and (block_len & 1): b.p += 1
            block_type = b.read(3)
            hi = b.read(16); lo = b.read(8)
            block_rem = block_len = (hi << 8) | lo
            if block_type == 2:
                al = [b.read(3) for _ in range(8)]; al_t = build_table(al, 8)
            if block_type in (1, 2):
                read_lengths(main_lens, 0, 256); read_lengths(main_lens, 256, main_n)
                main_t = build_table(main_lens, main_n)
                read_lengths(len_lens, 0, 249)
                len_t = build_table(len_lens, 249)
            elif block_type == 3:
                b.ensure(16)
                if b.n > 16: b.p -= 2
                b.n = 0; b.buf = 0
                R = list(struct.unpack_from("<III", b.d, b.p)); b.p += 12
            else:
                raise LZXError("bad block type %d at out=%d" % (block_type, len(out)))
        # decode until frame end or block end
        if block_type == 3:
            n = min(block_rem, frame_end - len(out))
            out += b.d[b.p:b.p + n]; b.p += n; block_rem -= n
        else:
            aligned = block_type == 2
            while block_rem > 0 and len(out) < frame_end:
                m = b.sym(main_t)
                if m < 256:
                    out.append(m); block_rem -= 1; continue
                m -= 256
                ml = m & 7
                if ml == 7: ml += b.sym(len_t)
                ml += 2
                mo = m >> 3
                if mo > 2:
                    extra = EXTRA_BITS[mo]
                    if not aligned:
                        off = POSITION_BASE[mo] - 2 + b.read(extra) if mo != 3 else 1
                    else:
                        off = POSITION_BASE[mo] - 2
                        if extra > 3:
                            off += b.read(extra - 3) << 3; off += b.sym(al_t)
                        elif extra == 3:
                            off += b.sym(al_t)
                        elif extra > 0:
                            off += b.read(extra)
                        else:
                            off = 1
                    R[2] = R[1]; R[1] = R[0]; R[0] = off
                elif mo == 0:
                    off = R[0]
                elif mo == 1:
                    off = R[1]; R[1] = R[0]; R[0] = off
                else:
                    off = R[2]; R[2] = R[0]; R[0] = off
                st = len(out) - off
                if st < 0: raise LZXError("match before start at out=%d" % len(out))
                if off >= ml:
                    out += out[st:st + ml]
                else:
                    for k in range(ml): out.append(out[st + k])
                block_rem -= ml
        if len(out) >= frame_end:
            if b.n > 0:
                b.ensure(16)
                if b.n & 15: b.remove(b.n & 15)
            frame_end = min(frame_end + 32768, out_len)
    return bytes(out[:out_len])
