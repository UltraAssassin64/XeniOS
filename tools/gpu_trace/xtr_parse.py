# Parse a xenia .xtr GPU trace: register state per draw/resolve.
# Packets are applied with predication (SET_BIN_MASK/SELECT), as the CP does.
# The Metal backend records no memory reads, so vertex data is not available.
import struct, sys, snappy
def be(d, i): return struct.unpack_from('>I', d, i*4)[0]
def f32(v): return struct.unpack('<f', struct.pack('<I', v))[0]
def parse(path, cb):
    data = open(path,'rb').read()
    ver, = struct.unpack_from('<I', data, 0)
    sha = data[4:44].decode(errors='replace'); title, = struct.unpack_from('<I', data, 44)
    off = 48
    regs = [0]*0x5003
    swaps = 0
    while off + 4 <= len(data):
        t, = struct.unpack_from('<I', data, off)
        if t in (0,2,4):  # buffer start / packet start
            _, base, count = struct.unpack_from('<III', data, off); off += 12
            if t == 4:
                pk = data[off:off+count*4]; off += count*4
                handle_packet(pk, regs, cb, swaps)
        elif t in (1,3,5): off += 4
        elif t in (6,7):
            _, base, enc, el, dl = struct.unpack_from('<IIIII', data, off); off += 20 + el
        elif t == 8:
            _, enc, el = struct.unpack_from('<III', data, off); off += 12 + el
        elif t == 9:
            off += 8; swaps += 1; cb('swap', regs, swaps)
        elif t == 10:
            _, first, cnt, ex, enc, el = struct.unpack_from('<IIIIII', data, off); off += 24
            raw = data[off:off+el]; off += el
            if enc == 1: raw = snappy.uncompress(raw)
            vals = struct.unpack_from('<%dI' % cnt, raw, 0)
            regs[first:first+cnt] = vals
        elif t == 11:
            _, comp, enc, el = struct.unpack_from('<IIII', data, off); off += 16 + el
        else:
            print('unknown cmd', t, 'at', off); break
    return sha, title
BIN=[0xFFFFFFFFFFFFFFFF,0xFFFFFFFFFFFFFFFF]
def handle_packet(pk, regs, cb, swaps):
    n = len(pk)//4
    i = 0
    while i < n:
        h = be(pk, i); typ = h >> 30
        if typ == 0:
            cnt = ((h >> 16) & 0x3FFF) + 1; base = h & 0x7FFF; one = (h >> 15) & 1
            for j in range(cnt):
                if i+1+j >= n: break
                r = base if one else base + j
                regs[r] = be(pk, i+1+j)
            i += 1 + cnt
        elif typ == 1:
            regs[h & 0x7FF] = be(pk, i+1); regs[(h >> 11) & 0x7FF] = be(pk, i+2); i += 3
        elif typ == 2: i += 1
        else:
            op = (h >> 8) & 0x7F; cnt = ((h >> 16) & 0x3FFF) + 1
            if op == 0x50: BIN[0] = (be(pk,i+1)<<32)|be(pk,i+2)
            elif op == 0x51: BIN[1] = (be(pk,i+1)<<32)|be(pk,i+2)
            elif op == 0x60: BIN[0] = (BIN[0] & ~0xFFFFFFFF) | be(pk,i+1)
            elif op == 0x61: BIN[0] = (BIN[0] & 0xFFFFFFFF) | (be(pk,i+1)<<32)
            elif op == 0x62: BIN[1] = (BIN[1] & ~0xFFFFFFFF) | be(pk,i+1)
            elif op == 0x63: BIN[1] = (BIN[1] & 0xFFFFFFFF) | (be(pk,i+1)<<32)
            if (h & 1) and not (BIN[0] & BIN[1]):
                i += 1 + cnt; continue
            if op in (0x2d, 0x55) and i+1 < n:
                ot = be(pk, i+1); idx = ot & 0x7FF; ty = (ot >> 16) & 0xFF
                basemap = {0:0x4000,1:0x4800,2:0x4900,3:0x4908,4:0x2000}
                if ty in basemap:
                    for j in range(cnt-1):
                        if i+2+j < n: regs[basemap[ty]+idx+j] = be(pk, i+2+j)
            elif op == 0x22 and i+2 < n:
                cb('draw', regs, be(pk, i+2))
            elif op == 0x36 and i+1 < n:
                cb('draw', regs, be(pk, i+1))
            elif op == 0x64:
                cb('xeswap', regs, 0)
            i += 1 + cnt
