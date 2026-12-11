"""Animation sections of a clip (FUN_927662d8): bit-packed 0x28-byte header at 0x48:
 frames, fps, avatar bones, prop bones, n_attach(3), n_expr(5), S0, S_expr, S_prop_end, total  (offsets rel. 0x70)
 [0,S0) avatar track, [S0,S_prop_end) prop track (same format), [S_prop_end,S_expr) 3 attachment channels, [S_expr,..) expression tracks."""
import sys, os, struct, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import reader
from anim_sample import qexp, f32, K
from mesh_dec import BitBuf

def decode_track(b, sec, frames):
    read, st = reader(b, (0x70 + sec) * 8)
    tf, cnt = read(32), read(32)
    recs = []
    for i in range(cnt):
        chans = []
        for c in range(3):
            tol = f32(read(32)); base = [f32(read(32)) for _ in range(3)]; w = [read(6) for _ in range(3)]
            chans.append((tol, base, w))
        recs.append(chans)
    recs = recs[::-1]
    bpf = sum(sum(c[2]) for r in recs for c in r); p0 = (0x70 + sec + 0xF6E) * 8; out = []
    for f in range(frames):
        read, st = reader(b, p0 + f * bpf); fr = []
        for r in recs:
            bone = []
            for tol, base, w in r:
                q = [read(n) for n in w]; sx, sy, sz = tol * K[0], tol * K[1], tol * K[2]
                y = base[1] + q[1] * sy; z = base[2] + q[2] * sz + (sz / 3.0 if q[1] & 1 else 0.0); x = base[0] + q[0] * sx + (sx * 0.5 if (q[1] ^ q[2]) & 1 else 0.0)
                bone.append((x, y, z))
            fr.append((bone[0], qexp(bone[1]), bone[2]))
        out.append(fr)
    return cnt, out, (p0 + frames * bpf + 7) // 8

def decode_expr(b, sec):
    x = b[0x70 + sec:]; fr, n = struct.unpack_from("<II", x, 0)
    pairs = [struct.unpack_from("<II", x, 8 + 8 * k) for k in range(n)][::-1]
    bb = BitBuf(x[0x30:]); p = 0; rows = []
    for f in range(fr):
        row = []
        for o, w in pairs: row.append(o + bb.get(p, w)); p += w
        rows.append(row)
    return pairs, rows          # per frame: [mouth, brow L, brow R, eye L, eye R] expression frame indices

def clip(b):
    h = BitBuf(b[0x48:0x70]); H = [h.get(32 * k, 32) for k in range(10)]
    frames, fps = H[0], f32(H[1])
    av = decode_track(b, 0, frames); pr = decode_track(b, H[6], frames) if H[3] else None
    ex = decode_expr(b, H[7])
    return dict(frames=frames, fps=fps, header=H, avatar=av, prop=pr, expr=ex)
