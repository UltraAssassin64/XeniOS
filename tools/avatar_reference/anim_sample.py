"""Avatar animation STRB clip decoder (plain clips, asset kind 1), as implemented by the avatar library linked into dash.xex.

Layout (offsets in the clip blob):
  0x48  header, 10 x u32 LE: frames, fps(f32), bones, ?, ?, ?, S0, S1, S2, total   (sections relative to 0x70)
  0x70  channel-table window, fixed 3950 (0xF6E) bytes, LSB-first bitstream of LE u32 words (reader FUN_927596f8):
          u32 frames, u32 count(=bones), then count x bone { T, R, S } channels of 146 bits each:
          f32 tolerance, f32 base x, f32 base y, f32 base z, u6 width x, u6 width y, u6 width z   (FUN_92763a88)
          NOTE: bone records are stored in reverse order (file record 0 = last bone)            (FUN_92765190)
  0x70+0xF6E  frame stream, frame-major: frame f starts at bit f*bpf, bones in memory order,
          each bone T,R,S, each x,y,z with its width (0-width axes take no bits)            (FUN_92766c10/927667c8)
Dequantisation (FUN_92761800), hexagonal close-packed lattice with step s = tol * (2, 2*sqrt(6)/3, sqrt(3)):
  y = base_y + qy*sy ; z = base_z + qz*sz + (qy odd ? sz/3 : 0) ; x = base_x + qx*sx + ((qy^qz) odd ? sx/2 : 0)
Rotation channel holds the quaternion logarithm v = axis*angle/2; the sampler (FUN_927649f0, VMX polynomial) maps it back:
  q = (sin|v| * v/|v|, cos|v|)   -> always a unit quaternion; |v| near pi/2 flips to the opposite hemisphere (pi - |v|).
"""
import sys, os, struct, math, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_decode import reader

K = (2.0, 2.0 * math.sqrt(6.0) / 3.0, math.sqrt(3.0))

def qexp(v):
    a = math.sqrt(v[0]**2 + v[1]**2 + v[2]**2)
    if a < 1e-12: return (v[0], v[1], v[2], 1.0)
    k = math.sin(a) / a
    return (v[0] * k, v[1] * k, v[2] * k, math.cos(a))

def f32(u): return struct.unpack("<f", struct.pack("<I", u))[0]

def decode(b):
    frames, fps_u, bones = struct.unpack_from("<III", b, 0x48)
    fps = f32(fps_u)
    read, st = reader(b, 0x70 * 8)
    tf, cnt = read(32), read(32)
    recs = []
    for i in range(cnt):
        chans = []
        for c in range(3):
            tol = f32(read(32)); base = [f32(read(32)) for _ in range(3)]; w = [read(6) for _ in range(3)]
            chans.append((tol, base, w))
        recs.append(chans)
    recs = recs[::-1]                     # stored reversed
    bpf = sum(sum(c[2]) for r in recs for c in r)
    p0 = (0x70 + 0xF6E) * 8
    out = []
    for f in range(frames):
        read, st = reader(b, p0 + f * bpf)
        fr = []
        for r in recs:
            bone = []
            for tol, base, w in r:
                q = [read(n) for n in w]
                sx, sy, sz = tol * K[0], tol * K[1], tol * K[2]
                y = base[1] + q[1] * sy
                z = base[2] + q[2] * sz + (sz / 3.0 if q[1] & 1 else 0.0)
                x = base[0] + q[0] * sx + (sx * 0.5 if (q[1] ^ q[2]) & 1 else 0.0)
                bone.append((x, y, z))
            fr.append(bone)
        out.append(fr)
    return dict(frames=frames, fps=fps, bones=cnt, bits_per_frame=bpf, data=out,
                end_byte=(p0 + frames * bpf + 7) // 8)

if __name__ == "__main__":
    b = open(sys.argv[1], "rb").read()
    r = decode(b)
    print("frames", r["frames"], "fps %.2f" % r["fps"], "bones", r["bones"], "bits/frame", r["bits_per_frame"],
          "stream end", hex(r["end_byte"]), "S0+0x70", hex(struct.unpack_from("<I", b, 0x60)[0] + 0x70))
    # sanity: exp-mapped rotations are unit; consecutive frames should be close (|dot| near 1); scale ~1
    worst = 1.0; smax = 0; nmax = 0
    for bi in range(r["bones"]):
        prev = None
        for fr in r["data"]:
            t, v, s = fr[bi]; q = qexp(v)
            nmax = max(nmax, abs(math.sqrt(sum(x*x for x in q)) - 1))
            if prev: worst = min(worst, abs(sum(a*b for a, b in zip(q, prev))))
            prev = q; smax = max(smax, max(abs(x - 1) for x in s))
    print("max |1-|q||=%.2e  min |dot(q_f,q_f+1)|=%.4f (min over all bones)  max |scale-1|=%.5f" % (nmax, worst, smax))
    for bi in (0, 33):
        print("bone", bi, "frames 34..39 quat:", [tuple(round(x, 3) for x in qexp(r["data"][f][bi][1])) for f in range(34, 40)])
    if len(sys.argv) > 2:
        with open(sys.argv[2], "w", encoding="utf-8", newline="") as fh:
            fh.write("frame,bone,tx,ty,tz,qx,qy,qz,qw,sx,sy,sz\n")
            for fi, fr in enumerate(r["data"]):
                for bi, (t, q, s) in enumerate(fr):
                    fh.write("%d,%d,%s\n" % (fi, bi, ",".join("%.6f" % v for v in (*t, *qexp(q), *s))))
        print("wrote", sys.argv[2])
