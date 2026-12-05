# Usage: python3 dump_draws.py <trace.xtr> <last frame index>
# One line per draw: EDRAM mode, primitive, surface pitch/MSAA, color and
# depth bases/formats, depth control, window scissor, window offset, viewport
# Y scale/offset, VTE and SC mode registers. Needs python-snappy.
import sys; sys.path.insert(0,'.')
from xtr_parse import parse, f32
cnt = {'draw':0}
frame=[0]
def s16(v): return v - 0x8000 if v & 0x4000 else v
def cb(kind, r, arg):
    if kind in ('swap','xeswap'):
        frame[0]+=1; print('---- swap', frame[0]); return
    if frame[0] > int(sys.argv[2]): return
    prim = arg & 0x3F; nidx = arg >> 16
    mode = r[0x2208] & 7
    si = r[0x2000]; pitch = si & 0x3FFF; msaa = (si >> 16) & 3; hiz = (si>>18)
    ci = [r[0x2001], r[0x2003], r[0x2004], r[0x2005]]; di = r[0x2002]
    wo = r[0x2080]; wox = wo & 0x7FFF; woy = (wo >> 16) & 0x7FFF
    tl = r[0x2081]; br = r[0x2082]
    sc = (tl & 0x7FFF, (tl>>16)&0x7FFF, br & 0x7FFF, (br>>16)&0x7FFF)
    mask = r[0x2104]
    cnt['draw'] += 1
    rts = ' '.join('c%d@%d/f%d' % (k, c & 0xFFF, (c>>16)&0xF) for k,c in enumerate(ci) if (mask >> (4*k)) & 0xF)
    dc = r[0x2200]
    print('%5d f%d mode%d prim%2d n%4d pitch%d msaa%d %s d@%d/f%d dc%08X sc(%d,%d)-(%d,%d) wo(%d,%d) vp y %.1f*%.1f vte%03X modecntl%08X' % (
        cnt['draw'], frame[0], mode, prim, nidx, pitch, msaa, rts, di & 0xFFF, (di>>16)&1, dc, *sc, wox, woy,
        f32(r[0x2111]), f32(r[0x2112]), r[0x2206], r[0x2205]))
sha, title = parse(sys.argv[1], cb)
print('sha', sha, 'title %08X' % title)
