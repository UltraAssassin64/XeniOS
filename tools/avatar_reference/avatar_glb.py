"""Build M's avatar as a textured, skinned GLB playing the real Wave clip, plus textured PNG frames.
usage: avatar_glb.py toc manifest.bin out_dir
Shading model (from the asset data; colour-slot meaning provisional):
  sampler 1 = diffuse (tex index a, UV set b); sampler 2 = tint mask (R = tint region 1); sampler 3 unused here.
  Body/head tint = manifest skin colour, hair tint = manifest hair colour, clothing tint = item colour (none for M's items).
  Head: 6 runtime layers, texture k on UV set k: 0 skin, 2 eyebrows (5 frames), 3 eyes (14), 4 mouth (14), 1/5 extra layers.
  Face layer textures are RGB masks: eyes R=iris, B=sclera; mouth R=lips, G=teeth; eyebrows R=brow colour; A = coverage."""
import sys, os, json, csv, math, re, struct, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from toc_parser import parse
from strb_blocks import walk
from mesh_dec import mesh_payload
from mesh_obj import decode_all
from mesh_vtx import half, dec3n
from mesh_tex import read_textures, untile, swap16, dxt_decode, write_png
from lzx import decompress
def unchunk(x):
    out_ = bytearray(); o = 0
    while o + 12 <= len(x):
        cs, off, us = struct.unpack_from("<III", x, o)
        if cs == 0: break
        out_ += decompress(x[o + 12:o + 12 + cs], us, 15); o += 12 + cs
    return bytes(out_)
from skel_dec import qmul, qrot

here = os.path.dirname(os.path.abspath(__file__))
toc, manifest, out = sys.argv[1], sys.argv[2], sys.argv[3]; os.makedirs(out, exist_ok=True)
d, v, c, l, R = parse(toc)
def blob(nm):
    i = next(r["index"] for r in R if r["name"] == nm); nx = R[i + 1]
    return d[nx["strb_off"]:nx["strb_off"] + nx["size"]]

# ---- manifest colours (9 ARGB words at 0xFC) ----
mb = open(manifest, "rb").read()
MC = [struct.unpack_from(">I", mb, 0xFC + 4 * k)[0] for k in range(9)]
rgb = lambda w: ((w >> 16) & 255, (w >> 8) & 255, w & 255)
COL = dict(skin=rgb(MC[0]), hair=rgb(MC[1]), lips=rgb(MC[2]), iris=rgb(MC[3]), brow=rgb(MC[4]), white=(245, 245, 245), teeth=(240, 240, 235))

# ---- textures ----
def tex_pixels(t, slice_=0):
    lin, bw, bh, bpb = untile(t, swap16(t["data"][slice_])); W, H, px = dxt_decode(lin, bw, bh, bpb); return W, H, px
def sample(tex, u, vv, wrap=True):
    W, H, px = tex
    if not wrap and not (0 <= u <= 1 and 0 <= vv <= 1): return (0, 0, 0, 0)
    x = int((u % 1.0) * W) % W; y = int((vv % 1.0) * H) % H
    return px[y][x]
def face_tex(nm, slice_=0):
    for p, t, sz, cn, da in walk(blob(nm), False):
        if t == 2:
            u = unchunk(blob(nm)[da:da + sz]); T, _ = read_textures(b"\0" * 8 + u, 0, 1); return tex_pixels(T[0], slice_)

ITEMS = [("MaleBody", "skin"), ("Head", "skin"), ("Swept from Left", "hair"), ("High Top Sneakers", None),
         ("Male Suit and Tie", None), ("Leather Biker Gloves", None)]
FACE = dict(eyes=face_tex("Soft Eyes"), brows=face_tex("Delicate Eyebrows"), mouth=face_tex("Grin Mouth"))

def lerp(a, b, t): return tuple(int(a[k] * (1 - t) + b[k] * t) for k in range(3))
def face_colour(uvs):
    col = COL["skin"]
    e = sample(FACE["eyes"], *uvs[3], wrap=False)
    if e[3]:
        r, g, b_, a = (x / 255 for x in e)
        c_ = tuple(min(255, int(r * COL["iris"][k] + (g + b_) * COL["white"][k])) for k in range(3)); col = lerp(col, c_, a)
    m = sample(FACE["mouth"], *uvs[4], wrap=False)
    if m[3]:
        r, g, b_, a = (x / 255 for x in m)
        c_ = tuple(min(255, int(r * COL["lips"][k] + g * COL["teeth"][k] + b_ * COL["white"][k])) for k in range(3)); col = lerp(col, c_, a)
    br = sample(FACE["brows"], *uvs[2], wrap=False)
    if br[3]:
        r, g, b_, a = (x / 255 for x in br)
        c_ = tuple(min(255, int(r * COL["brow"][k])) for k in range(3)); col = lerp(col, c_, a)
    return col

def bake_head(V, I, S=256):
    """Rasterise in UV0 space; per texel interpolate the other UV sets and composite the face layers."""
    img = [[COL["skin"] + (255,)] * S for _ in range(S)]
    U = [[(half(vv[5][2 * k]), half(vv[5][2 * k + 1])) for k in range(6)] for vv in V]
    for t in range(0, len(I), 3):
        ids = I[t:t + 3]; P = [(U[i][0][0] * S, U[i][0][1] * S) for i in ids]
        (ax, ay), (bx, by), (cx, cy) = P
        den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(den) < 1e-9: continue
        for y in range(max(0, int(min(ay, by, cy)) - 1), min(S - 1, int(max(ay, by, cy)) + 1) + 1):
            for x in range(max(0, int(min(ax, bx, cx)) - 1), min(S - 1, int(max(ax, bx, cx)) + 1) + 1):
                px_, py_ = x + 0.5, y + 0.5
                w0 = ((by - cy) * (px_ - cx) + (cx - bx) * (py_ - cy)) / den; w1 = ((cy - ay) * (px_ - cx) + (ax - cx) * (py_ - cy)) / den; w2 = 1 - w0 - w1
                if min(w0, w1, w2) < -0.02: continue
                uvs = [(w0 * U[ids[0]][k][0] + w1 * U[ids[1]][k][0] + w2 * U[ids[2]][k][0], w0 * U[ids[0]][k][1] + w1 * U[ids[1]][k][1] + w2 * U[ids[2]][k][1]) for k in range(6)]
                img[y][x] = face_colour(uvs) + (255,)
    return (S, S, img)

def tinted(diff, mask, tint):
    W, H, px = diff; mW, mH, mp = mask; outp = []
    for y in range(H):
        row = []
        for x in range(W):
            p = px[y][x]; m = mp[y * mH // H][x * mW // W][0] / 255.0 if mp[y * mH // H][x * mW // W][3] else 0.0
            row.append(lerp(p, tint, m) + (255,) if tint else p[:3] + (255,))
        outp.append(row)
    return (W, H, outp)

# ---- load parts ----
parts = []   # (name, submesh index, verts, indices, texture(W,H,px))
for nm, tint_key in ITEMS:
    u = mesh_payload(blob(nm)); H, subs, end = decode_all(u); T, _ = read_textures(u, end, H[6])
    for si, (s, vh, V, I) in enumerate(subs):
        if nm == "Head":
            tex = bake_head(V, I)
        else:
            samp = {e[1]: e for e in s["elems"] if e[0] == 1}
            diff = tex_pixels(T[samp[1][2]]); mask = tex_pixels(T[samp[2][2]]) if 2 in samp else None
            tex = tinted(diff, mask, COL[tint_key] if tint_key else None)
        parts.append((nm, si, V, I, tex))
    print("loaded", nm, len(subs), "submesh(es)")
# ---- type-4 patches: face shapes on the head, hiding templates on the body ----
from patch_dec import parse_patch
def patch_entries(nm):
    b = blob(nm)
    for p, t, sz, cn, da in walk(b, False):
        if t == 4: return parse_patch(b[da:da + sz])[0]
    return []
def apply_vertex_patch(target, e, stride):
    subs_ = [pt for pt in parts if pt[0] == target]; sizes = [len(pt[2]) for pt in subs_]; n = 0
    for r in e["verts"]:
        k = r["I"] // stride; si = 0
        while k >= sizes[si]: k -= sizes[si]; si += 1
        V = subs_[si][2]; old = V[k]
        V[k] = (r["P"], r["N"], r["W"], r["B"], r["C"], old[5]); n += 1
    return n
PATCHES = [("Sharp Chin", "Head", 0x34), ("Hooked Nose", "Head", 0x34), ("Shaped Ears", "Head", 0x34),
           ("Suit and Tie Hiding Template", "MaleBody", 0x28), ("Leather Biker Gloves Hiding Template", "MaleBody", 0x28)]
hidden = set()
for pn, target, stride in PATCHES:
    for e in patch_entries(pn):
        if e["kind"] == "vertex": print("patch", pn, "->", target, "vertices", apply_vertex_patch(target, e, stride))
        elif e["count"]: hidden |= set(e["values"]); print("patch", pn, "hides", e["count"], "triangles of", target)
for k, pt in enumerate(parts):
    if pt[0] == "MaleBody":
        I = pt[3]; I2 = [x for t in range(0, len(I), 3) if t // 3 not in hidden for x in I[t:t + 3]]
        parts[k] = (pt[0], pt[1], pt[2], I2, pt[4]); print("body triangles", len(I) // 3, "->", len(I2) // 3)
for nm, si, V, I, tex in parts:
    write_png(os.path.join(out, "tex_%s_%d.png" % (re.sub(r"\W+", "_", nm), si)), *tex)

# ---- skeleton + Wave clip ----
sk = json.load(open(os.path.join(here, "skel_920f97a8.json")))
frames = {}
for r in csv.DictReader(open(os.path.join(here, "wave_true_frames.csv"))):
    frames.setdefault(int(r["frame"]), {})[int(r["bone"])] = ([float(r[k]) for k in ("tx", "ty", "tz")], [float(r[k]) for k in ("qx", "qy", "qz", "qw")])
FPS = 20.06
def local_off(i):
    p = sk[i]["parent"]; return [sk[i]["world_pos"][k] - (sk[p]["world_pos"][k] if p >= 0 else 0) for k in range(3)]

# ---- GLB ----
bin_ = bytearray(); views = []; accs = []
def add_view(data, target=None):
    while len(bin_) % 4: bin_.append(0)
    views.append(dict(buffer=0, byteOffset=len(bin_), byteLength=len(data), **({"target": target} if target else {}))); bin_.extend(data); return len(views) - 1
def add_acc(data, ctype, count, typ, target=None, mn=None, mx=None, norm=False):
    a = dict(bufferView=add_view(data, target), componentType=ctype, count=count, type=typ)
    if mn is not None: a["min"] = mn; a["max"] = mx
    if norm: a["normalized"] = True
    accs.append(a); return len(accs) - 1
def png_bytes(W, H, px):
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in px)
    ch = lambda t, dd: struct.pack(">I", len(dd)) + t + dd + struct.pack(">I", zlib.crc32(t + dd) & 0xffffffff)
    return b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)) + ch(b"IDAT", zlib.compress(raw)) + ch(b"IEND", b"")

nodes = []; meshes = []; materials = []; images = []; textures = []
for i, bn in enumerate(sk):
    nodes.append(dict(name=bn.get("name_provisional", "bone%d" % i), translation=local_off(i)))
for i, bn in enumerate(sk):
    kids = [j for j, b2 in enumerate(sk) if b2["parent"] == i]
    if kids: nodes[i]["children"] = kids
ibm = b"".join(struct.pack("<16f", 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -b["world_pos"][0], -b["world_pos"][1], -b["world_pos"][2], 1) for b in sk)
skin = dict(joints=list(range(len(sk))), inverseBindMatrices=add_acc(ibm, 5126, len(sk), "MAT4"), skeleton=0)
mesh_nodes = []
for nm, si, V, I, tex in parts:
    pos = [vv[0] for vv in V]
    nrm = []
    for vv in V:
        n = dec3n(vv[1]); L = math.sqrt(sum(x * x for x in n)) or 1; nrm.append(tuple(x / L for x in n))
    uv = [(half(vv[5][0]), half(vv[5][1])) for vv in V]
    jw = []
    for vv in V:
        ws = [(vv[2] >> (8 * k)) & 0xff for k in range(4)]; js = [(vv[3] >> (8 * k)) & 0xff if ws[k] else 0 for k in range(4)]
        s_ = sum(ws) or 1; ws = [w * 255 // s_ for w in ws]; ws[ws.index(max(ws))] += 255 - sum(ws); jw.append((js, ws))
    attrs = dict(
        POSITION=add_acc(b"".join(struct.pack("<3f", *p) for p in pos), 5126, len(V), "VEC3", 34962, [min(p[k] for p in pos) for k in range(3)], [max(p[k] for p in pos) for k in range(3)]),
        NORMAL=add_acc(b"".join(struct.pack("<3f", *n) for n in nrm), 5126, len(V), "VEC3", 34962),
        TEXCOORD_0=add_acc(b"".join(struct.pack("<2f", *t) for t in uv), 5126, len(V), "VEC2", 34962),
        JOINTS_0=add_acc(b"".join(struct.pack("<4B", *j) for j, w in jw), 5121, len(V), "VEC4", 34962),
        WEIGHTS_0=add_acc(b"".join(struct.pack("<4B", *w) for j, w in jw), 5121, len(V), "VEC4", 34962, norm=True))
    idx = add_acc(b"".join(struct.pack("<H", i) for i in I), 5123, len(I), "SCALAR", 34963)
    images.append(dict(bufferView=add_view(png_bytes(*tex)), mimeType="image/png"))
    textures.append(dict(source=len(images) - 1, sampler=0))
    materials.append(dict(name="%s_%d" % (nm, si), doubleSided=True, pbrMetallicRoughness=dict(baseColorTexture=dict(index=len(textures) - 1), metallicFactor=0.0, roughnessFactor=0.8)))
    meshes.append(dict(name="%s_%d" % (nm, si), primitives=[dict(attributes=attrs, indices=idx, material=len(materials) - 1)]))
    nodes.append(dict(name="%s_%d" % (nm, si), mesh=len(meshes) - 1, skin=0)); mesh_nodes.append(len(nodes) - 1)

nf = len(frames); times = [f / FPS for f in range(nf)]
tacc = add_acc(b"".join(struct.pack("<f", t) for t in times), 5126, nf, "SCALAR", None, [0.0], [times[-1]])
samplers = []; channels = []
for i in range(len(sk)):
    off = local_off(i)
    tr = b"".join(struct.pack("<3f", *[off[k] + frames[f][i][0][k] for k in range(3)]) for f in range(nf))
    rq = b"".join(struct.pack("<4f", *frames[f][i][1]) for f in range(nf))
    samplers.append(dict(input=tacc, output=add_acc(tr, 5126, nf, "VEC3"), interpolation="LINEAR")); channels.append(dict(sampler=len(samplers) - 1, target=dict(node=i, path="translation")))
    samplers.append(dict(input=tacc, output=add_acc(rq, 5126, nf, "VEC4"), interpolation="LINEAR")); channels.append(dict(sampler=len(samplers) - 1, target=dict(node=i, path="rotation")))

gltf = dict(asset=dict(version="2.0", generator="avatar_glb.py (decoded Xbox 360 avatar assets)"), scene=0,
            scenes=[dict(nodes=[0] + mesh_nodes)], nodes=nodes, meshes=meshes, skins=[skin], materials=materials,
            images=images, textures=textures, samplers=[dict(magFilter=9729, minFilter=9729)],
            animations=[dict(name="Wave", samplers=samplers, channels=channels)],
            accessors=accs, bufferViews=views, buffers=[dict(byteLength=0)])
while len(bin_) % 4: bin_.append(0)
gltf["buffers"][0]["byteLength"] = len(bin_)
js = json.dumps(gltf, separators=(",", ":")).encode()
js += b" " * ((4 - len(js) % 4) % 4)
glb = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(bin_)) + struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(bin_), 0x004E4942) + bin_
open(os.path.join(out, "avatar_wave.glb"), "wb").write(glb)
print("GLB", len(glb), "bytes, nodes", len(nodes), "meshes", len(meshes), "frames", nf)

# ---- textured PNG frames (same FK + skinning as the GLB) ----
def pose(fr):
    W = []
    for bn in sk:
        i, p = bn["i"], bn["parent"]; t, q = frames[fr][i]
        off = [local_off(i)[k] + t[k] for k in range(3)]
        if p < 0: W.append((off, tuple(q)))
        else:
            pp, pq = W[p]; W.append(([pp[k] + c_ for k, c_ in enumerate(qrot(pq, off))], qmul(pq, tuple(q))))
    return W
def skinpos(V, W):
    res = []
    for vv in V:
        acc = [0.0, 0.0, 0.0]
        for k in range(4):
            w = ((vv[2] >> (8 * k)) & 0xff) / 255.0
            if not w: continue
            b = (vv[3] >> (8 * k)) & 0xff; rel = [vv[0][m] - sk[b]["world_pos"][m] for m in range(3)]; pr = qrot(W[b][1], rel)
            for m in range(3): acc[m] += w * (W[b][0][m] + pr[m])
        res.append(acc)
    return res
def render(fn, W, S=400):
    zb = [[-1e9] * S for _ in range(S)]; img = [[(236, 238, 244, 255)] * S for _ in range(S)]
    sc = S / 1.9; cx, cy = 0.0, 0.78
    Lg = (0.3, 0.5, 0.8); ln = math.sqrt(sum(x * x for x in Lg)); Lg = [x / ln for x in Lg]
    for nm, si, V, I, tex in parts:
        P = skinpos(V, W); UV = [(half(vv[5][0]), half(vv[5][1])) for vv in V]
        for t in range(0, len(I), 3):
            ids = I[t:t + 3]; a, b, c_ = (P[i] for i in ids)
            n = ((b[1]-a[1])*(c_[2]-a[2]) - (b[2]-a[2])*(c_[1]-a[1]), (b[2]-a[2])*(c_[0]-a[0]) - (b[0]-a[0])*(c_[2]-a[2]), (b[0]-a[0])*(c_[1]-a[1]) - (b[1]-a[1])*(c_[0]-a[0]))
            nl = math.sqrt(sum(k * k for k in n)) or 1; sh = 0.45 + 0.55 * abs(sum(n[k] / nl * Lg[k] for k in range(3)))
            pts = [((p[0] - cx) * sc + S / 2, S / 2 - (p[1] - cy) * sc, p[2]) for p in (a, b, c_)]
            (ax, ay, az), (bx, by, bz), (qx, qy, qz) = pts
            den = (by - qy) * (ax - qx) + (qx - bx) * (ay - qy)
            if abs(den) < 1e-12: continue
            for y in range(max(0, int(min(ay, by, qy))), min(S - 1, int(max(ay, by, qy)) + 1) + 1):
                for x in range(max(0, int(min(ax, bx, qx))), min(S - 1, int(max(ax, bx, qx)) + 1) + 1):
                    w0 = ((by - qy) * (x - qx) + (qx - bx) * (y - qy)) / den; w1 = ((qy - ay) * (x - qx) + (ax - qx) * (y - qy)) / den; w2 = 1 - w0 - w1
                    if w0 < 0 or w1 < 0 or w2 < 0: continue
                    z = w0 * az + w1 * bz + w2 * qz
                    if z > zb[y][x]:
                        uu = w0 * UV[ids[0]][0] + w1 * UV[ids[1]][0] + w2 * UV[ids[2]][0]; vv_ = w0 * UV[ids[0]][1] + w1 * UV[ids[1]][1] + w2 * UV[ids[2]][1]
                        col = sample(tex, uu, vv_)
                        zb[y][x] = z; img[y][x] = tuple(min(255, int(col[k] * sh)) for k in range(3)) + (255,)
    write_png(fn, S, S, img)
for fr in (0, 18, 36, 54, 72, 90):
    render(os.path.join(out, "wave_tex_%03d.png" % fr), pose(fr)); print("frame", fr)
