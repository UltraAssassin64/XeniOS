"""STRB avatar animation clip parser (structure level). stdlib only.
Layout (LE from 0x20; offsets absolute in the clip):
 0x00 'STRB' | 0x04 ver 1.0 | 0x06 format GUID | 0x18 u32 BE schema | 0x1C u32
 0x2C u8[4] flags (byte 2 == 0x04 -> animation clip) | 0x3C u16 asset kind (1 = animation)
 0x44 u32 1 | 0x48 u32 frame_count | 0x4C f32 fps | 0x50 u32 bone_count (71)
 0x54 u32 0 | 0x58 u32 3 | 0x5C u32 5 | 0x60 u32[4] section offsets (S0 = end of keyframe bitstream,
 S1 = S0+0xFE4, S2 = S0+0xF6E, S3 = tail) | 0x70 u32 frame_count (repeat) | 0x74 u32 bone_count (repeat)
 0x78 channel descriptor table: 54 x 73 bytes = 18 groups x (translation, rotation, scale):
     +0 f32 tolerance (7.0711e-6) | +4 f32[3] base/constant value (T ~ 0, R = quaternion xyz, S = 1,1,1)
     +16 u16 | +18..+72 three bit-packed parameter blocks (quantisation widths/ranges; not decoded)
 then the bit-packed keyframe stream up to S0, a fixed 4068-byte section, and a tail with BE floats.
"""
import sys, os, struct, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim_heads import clips

REC = 73; NREC = 54; KIND = ("translation", "rotation", "scale")

def parse_clip(b):
    if b[:4] != b"STRB" or b[0x2E] != 0x04 or b[0x3C:0x3E] != b"\x01\x00":
        return None
    frames, fps, bones = struct.unpack_from("<IfI", b, 0x48)
    sec = struct.unpack_from("<4I", b, 0x60)
    f2, b2 = struct.unpack_from("<II", b, 0x70)
    chans = []
    for k in range(NREC):
        o = 0x78 + k * REC
        tol, x, y, z = struct.unpack_from("<4f", b, o)
        chans.append(dict(channel=k, group=k // 3, kind=KIND[k % 3], tolerance=tol, base=[x, y, z],
                          params_hex=b[o+16:o+REC].hex()))
    stream_start = 0x78 + NREC * REC
    return dict(size=len(b), frames=frames, fps=round(fps, 3), duration_s=round(frames / fps, 3) if fps else None,
                bones=bones, frames_repeat=f2, bones_repeat=b2, sections=[hex(s) for s in sec],
                keyframe_stream=[hex(stream_start), hex(sec[0])], keyframe_bytes=sec[0] - stream_start,
                s1_minus_s0=sec[1] - sec[0], s2_minus_s0=sec[2] - sec[0], channels=chans)

if __name__ == "__main__":
    out_dir = sys.argv[3]
    rows = []; wave = None
    for name, b in clips():
        p = parse_clip(b)
        if not p:
            rows.append("%-36s %6d  (not a plain clip: prop/composite asset, kind %s)" % (name[:36], len(b), b[0x3C:0x3E].hex()))
            continue
        ok = p["bones"] == p["bones_repeat"] == 71 and p["frames"] == p["frames_repeat"]
        rows.append("%-36s %6d  frames=%4d fps=%6.3f dur=%6.2fs bones=%d kf_bytes=%6d B/frame=%6.1f S1-S0=%d S2-S0=%d %s" % (
            name[:36], p["size"], p["frames"], p["fps"], p["duration_s"], p["bones"], p["keyframe_bytes"],
            p["keyframe_bytes"] / p["frames"], p["s1_minus_s0"], p["s2_minus_s0"], "OK" if ok else "MISMATCH"))
        if "Generic Wave" in name: wave = dict(name=name, **p)
    open(os.path.join(out_dir, "anim_summary.txt"), "w", encoding="utf-8").write("\n".join(rows) + "\n")
    json.dump(wave, open(os.path.join(out_dir, "anim_wave_structure.json"), "w"), indent=1)
    print("\n".join(rows))
    # Phase 6: real per-frame decode (see anim_sample.py for the format, traced from dash.xex's avatar library)
    from anim_sample import decode, qexp
    for name, b in clips():
        if "Generic Wave" in name and b[0x3C:0x3E] == b"\x01\x00":
            r = decode(b)
            with open(os.path.join(out_dir, "wave_frames.csv"), "w", encoding="utf-8", newline="") as fh:
                fh.write("frame,bone,tx,ty,tz,qx,qy,qz,qw,sx,sy,sz\n")
                for fi, fr in enumerate(r["data"]):
                    for bi, (t, v, sc) in enumerate(fr):
                        fh.write("%d,%d,%s\n" % (fi, bi, ",".join("%.6f" % x for x in (*t, *qexp(v), *sc))))
            print("wave_frames.csv: %d frames x %d bones" % (r["frames"], r["bones"]))
            break
