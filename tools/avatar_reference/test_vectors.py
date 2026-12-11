"""Test vectors for the C++ avatar port: given a $SystemUpdate folder (and optionally an avatar manifest),
print counts/checksums the port must reproduce.  Python stdlib only; reads the inputs, writes nothing.

usage: python -I test_vectors.py <$SystemUpdate folder> [avatar_manifest.bin]

The avatar manifest is the XPROFILE_GAMERCARD_AVATAR_INFO_1 payload from a profile (not in the update).
"""
import sys, os, struct, hashlib, tempfile, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scan_lib import Stfs
from toc_parser import parse
from strb_blocks import walk
from mesh_dec import mesh_payload
from mesh_obj import decode_all
from mesh_tex import read_textures
import anim_sample

su = sys.argv[1]
pkg = os.path.join(su, "FFFE07DF00000002")
st = Stfs(open(pkg, "rb").read())
ents = {e["name"]: e for e in st.files()}
toc_bytes = st.read_file(ents["AvatarAssetPack.toc"])
print("[stfs] FFFE07DF00000002 files:", sorted(n for n, e in ents.items() if not e["dir"]))
print("[toc] size", len(toc_bytes), "sha1", hashlib.sha1(toc_bytes).hexdigest())

tmp = tempfile.NamedTemporaryFile(delete=False, suffix=".toc"); tmp.write(toc_bytes); tmp.close()
try:
    d, ver, count, langs, R = parse(tmp.name)
finally:
    os.unlink(tmp.name)
items = [r for r in R if not r["data_only"]]
print("[toc] version", ver, "records", count, "languages", langs, "named items", len(items),
      "data-only", count - len(items), "blobs", sum(1 for r in R if r["strb_off"]))

def blob(i):          # blob for record i is stored in record i+1's (offset, size)
    nx = R[i + 1]; return d[nx["strb_off"]:nx["strb_off"] + nx["size"]]
def by_name(nm): return next(r["index"] for r in R if r["name"] == nm)

# manifest resolution
if len(sys.argv) > 2:
    man = open(sys.argv[2], "rb").read()[:1000]; NS = bytes.fromhex("c1c8f109a19cb2e0"); j = man.find(NS); n = ok = 0; names = []
    while j != -1:
        idx = struct.unpack_from(">H", man, j - 4)[0]; mm = struct.unpack_from(">I", man, j - 8)[0]
        n += 1; ok += (idx < len(R) and R[idx]["mask"] == mm); names.append(R[idx]["name"] if idx < len(R) else "?")
        j = man.find(NS, j + 1)
    print("[manifest] asset ids", n, "mask matches", ok, "items:", names)
    print("[manifest] colours @0xFC:", ["%08x" % struct.unpack_from(">I", open(sys.argv[2], "rb").read(), 0xFC + 4 * k)[0] for k in range(9)])

# Wave clip (plain clip; real Wave = record named "Animation Generic Wave")
c = anim_sample.decode(blob(by_name("Animation Generic Wave")))
f0 = c["data"][0]
qs = [anim_sample.qexp(b[1]) for b in f0]
print("[clip Wave] frames", c["frames"], "fps %.4f" % c["fps"], "bones", c["bones"], "bits/frame", c["bits_per_frame"], "end byte", hex(c["end_byte"]))
print("[clip Wave] frame0 sum(qx,qy,qz,qw) = (%.6f, %.6f, %.6f, %.6f)" % tuple(sum(q[k] for q in qs) for k in range(4)),
      " sum(T) = (%.6f, %.6f, %.6f)" % tuple(sum(b[0][k] for b in f0) for k in range(3)))
print("[clip Wave] max |q|-1 over all frames: %.2e" % max(abs(math.sqrt(sum(x * x for x in anim_sample.qexp(b[1]))) - 1) for fr in c["data"] for b in fr))

# meshes
for nm in ("MaleBody", "Head", "Male Suit and Tie"):
    i = by_name(nm); b = blob(i); u = mesh_payload(b)
    H, subs, end = decode_all(u); T, _ = read_textures(u, end, H[6])
    print("[mesh %s] blocks %s payload %d sha1 %s" % (nm, [t for p, t, sz, cn, da in walk(b, False)], len(u), hashlib.sha1(u).hexdigest()[:16]))
    for si, (s, vh, V, I) in enumerate(subs):
        ws = set(sum((vv[2] >> (8 * k)) & 255 for k in range(4)) for vv in V)
        print("   submesh %d: fmt %d stride 0x%X verts %d tris %d indices %d weight sums %s pos-sum (%.4f, %.4f, %.4f)" % (
            si, s["fmt"], s["stride"], len(V), len(I) // 3, len(I), sorted(ws), *[sum(vv[0][k] for vv in V) for k in range(3)]))
    print("   textures:", [(t["width"], t["height"], "fmt 0x%X" % t["fmt"], "slices %d" % t.get("count", 1), "empty" if t.get("empty") else "data") for t in T])
