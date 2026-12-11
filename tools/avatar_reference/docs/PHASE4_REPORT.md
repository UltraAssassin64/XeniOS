# Phase 4: Xbox 360 avatar asset formats (dashboard 17559)

All outputs are in this folder. G:\ was only read.

## 1. TOC format (`toc_parser.py`, `toc_main.csv`, `toc_legacy.csv`)

The header is big endian:

| Offset | Field |
|---|---|
| 0x00 | GUID[16] |
| 0x10 | Namespace `01c8f109a19cb2e0` |
| 0x18 | u32 version (2 = main, 1 = Legacy) |
| 0x1C | u32 record count (1282 main, 44 Legacy) |

Records start at 0x28 (main, stride 0x10C) or 0x20 (Legacy, stride 0xF8).

| Record offset | Field |
|---|---|
| +00 | u32 STRB offset (absolute, 0 = none) |
| +04 | u32 size |
| +08 | u32 component mask (0x1 head, 0x2 body, 0x4 hair, 0x8 shirt, 0x10 trousers, 0x20 shoes, 0x2000 eyes, 0x4000 eyebrows, 0x8000 mouth, 0x80000 nose, 0x100000 chin, 0x200000 ears, 0x400000 animation, …) |
| +0C | u8[3] flags (`000002` = data-only record) |
| +A0 | u32 sort / subcategory |
| +A4 | u8 has_link |
| +A8 | 16-byte linked asset ID (a cross-reference, not the item's own ID) |
| +C4 | u32[N] UTF-16BE name offsets (N = 18 main / 13 Legacy, slot 0 = English) |

- The main TOC has 1103 named items, 179 data-only records and 1102 STRB blobs.
- 7 items have no blob of their own and use the data-only record just before them.
- MaleBody (index 0) has no blob in either TOC: its offset field holds 0x12 (main) or 0x1 (Legacy).
- **Legacy V1** holds exactly the first 44 main records (MaleBody, FemaleBody, Head and the 41 animations), each as its own STRB.

**How items are keyed:** a manifest asset ID is `u16 TOC record index` + `u16 gender (1 = male, 2 = female, 3 = both)` + `c1c8f109a19cb2e0` + 4 bytes. There is no hidden ID: the "ID-less" records are simply addressed by their position in the index. In the manifest, each ID is preceded by a u32 component mask, and that mask equals the TOC record's mask. All 16 items in M's profile resolve this way with matching masks (`manifest_resolved.csv`): Sharp Chin, Hooked Nose, Shaped Ears, Grin Mouth, Soft Eyes, Delicate Eyebrows, MaleBody, Head, Swept from Left, High Top Sneakers ×2, Male Suit and Tie, Leather Biker Gloves, Jeans, Male Power Tee, Swept from Left (second hair slot).

## 2. STRB container (`strb_survey.py`, `strb_codec.py`, `strb_frames.py`, `strb_ent.py`)

The constant fields hold across all 1102 TOC blobs, the DashPack sleep animations and the blobs embedded in the XEXs:

| Offset | Value | Meaning |
|---|---|---|
| 0x00 | `STRB` | magic |
| 0x04 | `01 00` | version |
| 0x06 | `59bde08b-4909-4ee4-b991-ada87b7c0b6b` | format GUID, constant |
| 0x16 | `01 04` | constant |
| 0x18 | u32 BE, 14 values (0x421, 0x47F, 0x4EA–0x4EF, …) | schema or tool version (does not track category) |
| 0x1C | u32 LE, varies | |
| 0x20 | LE 8 | constant |
| 0x24 | LE 0xF | constant |
| 0x28 | LE 1 | constant |
| 0x2C | u8[4] | flags |
| 0x30 | u32 | variable flags |
| 0x38 | `00000200` | constant |
| 0x3C onward | LE | block descriptors |

The header from 0x20 on is little endian. 267 face-feature blobs carry a template reference `0200 0300 c1c8f109a19cb2e0` at +0x58.

- **Animations are not compressed.** Entropy is about 6.97 bits/byte, with about 16 little-endian float 1.0 values per blob, so they are plain LE structured data and can be parsed directly.
- Meshes and textures (body/head 7.99, clothing 7.89) are high entropy. They probably hold DXT textures and packed vertex data, possibly with compressed sections.
- **Codec trials:** zlib, raw deflate and gzip at every offset from 0x18 to 0x400, xz/auto, raw LZMA1 and a bz2 magic search found only spurious hits under 450 bytes (noise). XMemCompress LZX-native framing (0xFF + sizes chained to the end of the blob) matched only by chance (37/1102, at random offsets). **No stdlib codec decodes the payload.**

## 3. STRB loader

- **dash.xex** (load address 0x92000000): the strings "STRB" (0x920F9A50), "Location not recognized as a Structured Binary" (0x920F9A54) and "Structured Binary version too high" (0x920F9A84) are referenced from the function at about **0x92769D08–0x92769F04** (xrefs at 0x92769DC8, 0x92769EC4 and 0x92769E20). That function calls only local code (0x92769D08 and an error helper at 0x92199D80), with no imports.
- The decompression strings in dash.xex belong to its built-in libpng/zlib, not to STRB.
- XMemCompress is a static library, so it isn't an import. Imports are xam.xex (312 ordinals) and xboxkrnl.exe (211 ordinals). The list is in `dash_import_ordinals.txt`, to check against Xenia's kernel export table for the LDI* (LZX) ordinals.
- The same STRB loader strings also appear in **xam** and AvatarEditor.xex.

## 4. LZX: works (`lzx.py`, `xexlzx.py`, output in `pe\`)

I wrote a pure-Python LZX decoder (libmspack semantics) and an XEX "normal" deblocker. **Check:** decompressing `$flash_dash.xex` gives an image byte-identical to the plain dash.xex image (16.9 MB).

| Image | Size | Load address | Time |
|---|---|---|---|
| xam | 6.36 MB | 0x815F0000 | 3 s |
| signin | 274 KB | 0x90100000 | 0.1 s |
| bootanim | 639 KB | 0x98000000 | 0.4 s |

What the decompressed images contain:

- **xam** references **avatarcore.xex and avatarsyscore.xex**. Neither is in this update, so the XAvatar runtime appears to live in separate modules. xam also has the asset paths `\System??\AvatarAssetPack`, `%s\AvatarAssetPack`, `%s:\AvatarAssets` and `%s/%08x/avataritems/v2/%s.bin`, plus the avatar-awards code and the STRB loader.
- **signin**: only DefaultAvatar.png and the avatar-sync URLs. There is no walk/wave animation data.
- **bootanim** ("Xbox360 Startup Animation", bootanim.pdb) has no avatar content. It is a self-contained renderer with a WAVE audio resource.
- No sign-in walk animation was found anywhere in this update. It is probably in avatarcore or avatarsyscore.

## 5. Animation clips (`anim_parser.py`, `anim_summary.txt`, `anim_wave_structure.json`)

**What's decoded:** the clip header, frame count, frame rate, bone count and the per-channel table. **What isn't:** the per-frame keyframe stream, which is bit-packed.

There are 66 animation STRBs (52 from the TOC, 14 from DashPack). 53 of them are plain animation clips (kind 1). The other 13 are composite assets (kind 3/4): Generic Stand 0, Generic Idle 1–8 and 10, Sheep/Teddy Interact, and DashPack's Sleep_Sheep, Sleep_Snore_Sheep and Sleep_TeddyBear loops. These carry props, so they are presumably meshes plus animation.

**Clip header** (little endian from 0x20):

| Offset | Field |
|---|---|
| 0x48 | u32 frame count |
| 0x4C | f32 frame rate (about 20 fps for TOC clips, 15 fps for DashPack) |
| 0x50 | u32 bone count |
| 0x60 | u32[4] section offsets |
| 0x70 / 0x74 | frame count and bone count, repeated |

**Cross-check:** every one of the 53 clips has bones = 71, and every one repeats its frame count and bone count consistently, so the avatar skeleton has 71 bones. Example: Wave is 68 frames at 20.1 fps, 3.38 s.

**Channel table** at 0x78: 54 records of 73 bytes, forming 18 groups of (translation, rotation, scale).
- Each record starts with a tolerance of 7.0711e-6, then a float3 base value: translation about 0, rotation as quaternion xyz, scale 1,1,1.
- The rest of each record is three bit-packed parameter blocks (quantisation and range), not decoded.
- Only 18 of the 71 bones have a channel group. My guess is that the remaining bones are driven elsewhere, perhaps by the fixed section described below; this isn't confirmed.

**After the table:**
- The keyframe bitstream runs up to S0 (about 75–230 bytes per frame).
- Next is a section whose size from S0 to S2 is always 3950 bytes; S1−S0 varies (4068–5641). I suspect this holds the rest of the skeleton or face/expression data, but that's unconfirmed.
- The S3 tail holds big-endian floats.

**Next step for real per-frame data:** decoding the bitstream needs the decoder. dash.xex links the XDK avatar library (libx), so that library's animation sampler can be found in the plain dash.xex image with Ghidra. avatarcore.xex isn't available.

`anim_wave_structure.json` contains Wave's header and all 54 channel descriptors (base values and raw parameter bytes). It is **not** a per-frame bone matrix, because the frames can't be decoded yet.

**Note:** `G:\SystemUpdate_17559_USB\SystemUpdate_17559_USB (1).zip` is a zipped copy of the same `$SystemUpdate` folder (152 entries). It does not contain avatarcore.xex or avatarsyscore.xex.

## 6. Phase 6: animation format decoded from dash.xex (Ghidra)

**Tools installed:**
- Ghidra 12.2 (ghidra_12.2_PUBLIC_20261016.zip, SHA-256 verified) at `%USERPROFILE%\Tools\ghidra_12.2_PUBLIC`.
- XEXLoaderWV 12.2 in its `Ghidra\Extensions`.
- The existing JDK 22 at `C:\Program Files\Java\jdk-22`; no new JDK was installed.
- One change to the installed Ghidra: `support\launch.properties` gets VMARGS that put its settings, cache and temp folders in `%USERPROFILE%\Tools\ghidra_home`. Without them, Felix OSGi fails with "data file must be inside the data dir".

**How the dashboard was loaded:**
- XEXLoaderWV failed on dash.xex ("retail import failed after memory mapping").
- So the LZX-unpacked image `pe\dash_flash.pe` was imported raw: BinaryLoader, base 0x92000000, `PowerPC:BE:64:A2ALT-32addr`.
- Pre-scripts:
  - `FixSave.java` defines `__savegprlr_14..31` / `__restgprlr_*` at 0x92198BF0 / 0x92198C40.
  - `PdataFuncs.java` creates 28,348 functions from `.pdata`.
- Post-fix: `FixCalls.java` makes calls to the save helpers fall through. This regrew 11,085 truncated functions.
- Limitation: VMX128 instructions don't decode in this language, so a few maths helpers had to be read by hand.
- Project: `gh\avatar2`. Scripts are in `gh\scripts`.

**Avatar library in dash (0x92759xxx-0x9276Bxxx):**
- STRB reader: 0x92769D68, with GUID check 0x59BDE08B in 0x9276AFE0.
- Generic bit-field reader: `FUN_927596f8(buf, bitoff, nbits, out)`. It reads LSB-first from little-endian u32 words (the words are byte-swapped by 0x92763210).
- Lua glue: `LoadAnimation` / `LoadStockAnimation` sit in luaavatar.cpp at 0x9290F098 / 0x9290F168 and are dispatched through 0x927608C0 → 0x92760550.

**Plain clip format (asset kind 1).** Decoder: `anim_sample.py`. It is driven by `anim_parser.py`, which now also writes `wave_frames.csv`.

- **Header at 0x48**, u32 fields:
  - frames
  - fps (f32)
  - bones (71)
  - three unknown fields (0, 3, 5)
  - S0, S1, S2, total
  - The section offsets are relative to 0x70.
- **Channel-table window at 0x70**, a fixed 3,950 bytes (0xF6E), bit-packed:
  - u32 frames, then u32 count.
  - Then count bone records, each made of three 146-bit channels: T, R, S.
  - Each channel is: f32 tolerance, f32 base x/y/z, then u6 widths x/y/z (FUN_92763a88).
  - **Bone records are stored last-bone-first** (FUN_92765190).
  - My earlier "54 × 73-byte records" reading was a coincidence of sizes. The real layout is 71 × 438 bits.
- **Frame stream at 0x70 + 0xF6E:**
  - Frame f starts at bit f × bpf, where bpf is the sum of all widths (FUN_92766c10: `frame*bpf + 0x7B70`).
  - Within a frame, bones are in order. Each bone has T, then R, then S, and each of those has x, y, z.
  - A zero-width axis is constant and takes no bits.
- **Dequantisation** (FUN_92761800) uses a hexagonal-close-packed lattice. The step is s = tol × (2, 2√6/3, √3); these constants are set by an initialiser at 0x92937F88 into 0x9295A680.
  - `y = by + qy·sy`
  - `z = bz + qz·sz (+ sz/3 if qy odd)`
  - `x = bx + qx·sx (+ sx/2 if (qy^qz) odd)`
- **Rotation** is stored as the quaternion log v = axis·angle/2, and the sampler converts it back with a VMX polynomial (FUN_927649f0):
  - q = (sin|v|·v/|v|, cos|v|), which is always a unit quaternion.
  - Values near |v| = π/2 flip to the other hemisphere (π − |v|), which is the same rotation.

**Validation:**
- In all 57 plain clips (pack plus DashPack), the computed stream end equals S0 + 0x70 to the byte.
- Wave: 68 frames × 71 bones at 20.1 fps, 1,711 bits/frame.
  - All quaternions are unit.
  - Consecutive frames are continuous: min |dot| = 0.962 over all bones, including bone 33 (the waving arm) as it crosses a hemisphere flip.
  - Scale is exactly 1.
- Four clips show a single-frame jump on one bone, e.g. bone 64 in Female Confused. That is a one-axis bone snapping between two poses, which looks like a discrete control channel and not a decode error.
- Bone names and hierarchy are not in the clip. They come from the skeleton/body asset.

**Composite clips (kind 3/4):**
- The loader is FUN_927662d8.
- It reads a 0x28-byte header and two 3,950-byte channel tables (0x2BEC apart in the object).
- Then comes a 2-channel table (FUN_92764ea8; entries 0x68 bytes) and a frame section.
- Not decoded yet.

**Mesh path:** decoded; see section 7, which replaces the earlier notes here. Corrections to what this section first said:
- Mesh payloads ARE LZX-compressed (chunked, 32 KB window).
- Shipped assets use vertex formats 3 and 6 (strides 0x28/0x34), not 7. Formats 1–6 share one bit-packed layout; format 7 (FUN_9275d828, Z negated) is not used by any asset checked.
- The 0x2C-byte records (FUN_92759848) are the embedded textures.
- The clip names in the tables above came from the TOC before the off-by-one fix (section 7): the real name of each TOC-labelled clip is the previous record's name.

**Engine:** the avatar library linked into dash is the decoder for these assets. avatarcore.xex and avatarsyscore.xex (on the console HDD; not in the update, the NAND dumps or the USB backup) are still needed for the full runtime renderer and sign-in behaviour.

## 7. Phase 6b: mesh and texture decoding (supersedes the mesh notes in section 6)

**TOC mapping fix:** each item's (strb_offset, size) pair sits in the NEXT record's first two words, so the blob for record i is read from record i+1. Record 0's slot overlaps the language count. Before this fix every TOC-derived name was off by one, including the clip names in section 6 (e.g. the clip I labelled "Female Confused" is really "Female Angry"). wave.strb is unaffected. Script: mesh_extract2.py.
Block types per item: 3 = mesh, 1 = animation, 2 = eyebrow/eye/mouth texture, 4 = chin/face shape, 7 = extra on 39 tops (colour table), 5 = prop extra (sheep/teddy). None of these blocks holds a skeleton.

**Mesh block (type 3):** chunks of [u32 compressed size, u32 output offset, u32 output size, LZX data] with a 32 KB window. Decompressed layout:
- 12-u32 top header. [5] = submesh count, [6] = texture count.
- Per submesh:
  - 0x21-byte header with id, element count, tris, verts, format (1–6) and stride (0x20 + 4×(fmt−1)).
  - n × 0x18 element records.
  - Vertex block: 0x37-byte bit header: count, position HCP channel, then four (offset, width) field pairs.
  - Index block.
- Vertex stream starts at bit 0x1B2. Each vertex holds:
  - the lattice position (same dequantisation as the animations);
  - normal: 32-bit 11:11:10 signed;
  - bone weights: 4×u8 summing to 255;
  - bone indices: 4×u8, range 0–70, which matches the 71-bone animation rig;
  - vertex colour: ARGB, always grey with alpha 255 (baked ambient occlusion, 0–255);
  - 2×fmt float16 values, i.e. fmt UV pairs.
- Index block: u32 count, u16 bias, u16 bit width (10–11), then packed indices.
- Texture records: u32 destination offset, u32 size, then a 0x21-byte bit header: D3DFORMAT, width, height, buffer size, slice stride, slice count, empty bit, tile bit, row bytes, rows. Then linear DXT data with 16-bit word swap.
  - Bodies and clothes embed DXT1/DXT5 textures (32² to 128²).
  - Head textures are empty, runtime-filled placeholders: a 128² skin target and atlases for eyes ×5 and brows/mouth ×14.

**Checks:**
- All indices are within range and there are no degenerate triangles.
- Every vertex's weights sum to 255.
- Front-view renders look right:
  - MaleBody and FemaleBody: T-pose.
  - Head: two mirrored halves.
  - Male Suit and Tie: jacket plus trousers in 2 submeshes.
  - Jeans: correct.
- The denim/suit PNGs show the expected art.

**Outputs** in mesh2\export: OBJ, MTL, PNG and a _skin.csv (per-vertex bone/weight) file for each of MaleBody, FemaleBody, Head, Male Suit and Tie, Black Skinny Fit Jeans and Worn Jeans.
Scripts: mesh_dec.py, mesh_vtx.py, mesh_obj.py (decode_all), mesh_tex.py, mesh_export.py, mesh_render.py.

**Skeleton:** not in the asset pack; found in dash.xex (section 8).

## 8. Phase 6c: skeleton, face assets, extras, assembled avatar

**Skeleton (found in dash.xex, not provisional):**
- FUN_92762cf0 → FUN_92762c90 picks one of two built-in blobs: PTR_DAT_9295a68c[0/1] (0x920f9588 / 0x920f97a8, 538 bytes each). The choice is by version: blob 2 when DAT_92a75384 ≥ 3.
- Reader is FUN_927629f0 / FUN_92762598 / FUN_92762690. The format (bit-packed, LSB-first) decodes exactly to the last bit:
  - u32 bone count (71);
  - translation channel @bit 0x20 and rotation channel @bit 0xB2 (the same 146-bit HCP channel as the animations);
  - then from bit 0x144, per bone: u8 parent (0xFF = root), position, rotation.
- Positions are model-space bind positions (T-pose). Rotations are identity. Parents are always < index.
- The two blobs have the same hierarchy; heights are 1.139 and 1.191.
- Blob 2 matches the current meshes: skinned-vertex clusters sit ~2 cm from their bones on average, against 7.5 cm for blob 1.
- Outputs: skel_dec.py, skel_920f97a8.json / skel_920f9588.json (parent, bind position, provisional joint name), skel_dump.txt.
- Joint names are mine, inferred from geometry: root/pelvis 0, spine 1, chest 5, neck 14, head 19, hips 2/3, knees 6/8, ankles 11/15, toes 21/23, clavicles 12/16, shoulders 20/22, elbows 25/28, wrists 33/36, 4 fingers × 3 joints + thumb, twist bones, 2 hand prop bones per hand.

**Animation ↔ skeleton:**
- Animation bone i = skeleton bone i (after the stream reversal).
- T is an offset added to the bind local offset (world_i − world_parent); R is the local rotation.
- With this, FK + linear blend skinning gives correct motion.
- This also confirmed the TOC off-by-one: the old wave.strb is actually "Generic Clap". The real Wave clip has 108 frames at 20 fps (clip_wave_true.strb, wave_true_frames.csv).

**Per-vertex field 4:** vertex colour, ARGB grey with alpha 255 (baked AO).

**Type 2 (eyes, eyebrows, mouths, …):**
- Chunked LZX holding one texture header (the mesh texture-record layout without the 8-byte prefix) plus slices. All decode exactly (face_tex.py; samples in face\).
- Formats:
  - 128×64 DXT5 with 14 slices for mouths and eyes (mask 0x2000/0x8000: expression frames);
  - 5 slices for eyebrows;
  - single 128×64 for masks 0x10000/0x40000;
  - 128×128 tiled DXT5 for mask 0x20000.
- Eyebrow art is a solid-red tint mask; colour is applied at runtime.
- These fill the Head's empty atlas slots.

**Type 4 (chin, nose, ears and the 231 clothing "Hiding Templates"):**
- Two 0x20-byte entries, then a format-1-style vertex block at +0x3C.
- Entry 1's first word is the vertex count; the bit total then matches exactly (e.g. 110 × 109 bits for Large Chin).
- The entries reference the target asset's index/vertex buffer sizes (0x13D4 / 0x8400 = the Head's).
- Per vertex:
  - absolute position, in the chin region for chins;
  - 32 bits + 16 bits not yet identified (not an 11:11:10 normal or half floats);
  - 19-bit vertex colour;
  - implied single bone 19 (head) at weight 255.
- So these are replacement vertex sets for part of the head. How they map onto head vertices is still open.

**Type 7 (39 tops):** colour/tint table. u32 swatch count, 3 × (default ARGB, u32), then count × 3 RGB triples (user-selectable presets).
**Type 5 (sheep/teddy props):** a small rig/animation (count fields 0x1D/0x0E/0x12, then the usual HCP channel). Not decoded.

**Assembled avatar** (avatar_build.py → avatar\):
- Parts, from M's manifest: MaleBody, Head, Swept from Left, High Top Sneakers, Male Suit and Tie, Leather Biker Gloves.
- Outputs: avatar_bindpose.obj/png, avatar_wave_f0.obj, and Wave renders avatar_wave_00…90.png.
- Not yet applied:
  - face features (chin/nose/ears morphs, eye/brow/mouth atlases);
  - body-hiding templates;
  - tints;
  - textures in the composite render (flat colours only).

## 9. Phase 6d: textured, skinned GLB of M's avatar (supersedes the type-4 notes in section 8)

**Texture binding (submesh element records, now kept in decode_all as s["elems"]):**
- type 3 = shader constant (id, float4): ids 22/23/24 are the three tint colours (default 0 = not set); 27 is unknown.
- type 1 = sampler binding (sampler id, texture index, UV set, address mode).
- Clothing/body/hair samplers:
  - 1 = diffuse;
  - 2 = tint mask (R = tint region 1);
  - 3 = a mostly empty 32² DXT5, unused here.
- Body and hair diffuse are flat placeholders with an all-red mask, so the final colour is the profile's skin or hair colour.
- Head samplers 5/6/7/9/12/11 → runtime textures 0..5 on UV sets 0..5:
  - 0 = skin (128²);
  - 2 = eyebrows (5 frames);
  - 3 = eyes (14);
  - 4 = mouth (14; its UVs cross the face midline);
  - 1/5 = layers for mask 0x10000/0x40000 items, not worn by M.
- Each head half is a separate submesh with overlapping UV0, so each half gets its own baked texture.

**Profile colours:** 9 ARGB words at manifest offset 0xFC. Order (provisional): skin, hair, lips, iris, eyebrow, eye shadow, facial hair, (white), (blue).
**Face layer textures are RGB masks:** eyes R = iris, B = sclera; mouth R = lips, G = teeth; brows R = brow colour; alpha = coverage. Frame 0 is used.

**Type 4 = patch block, now fully decoded (patch_dec.py):** a list of entries, each 0x20 bytes: u32 count, u32 target buffer size (the target asset's index or vertex buffer), 8-byte target selector, 8-byte namespace, u32 0, u32 W.
- **Index entry:** count × W-bit sorted triangle ids of the target to hide. W = 12 for the bodies.
  - Suit and Tie hides 962 of the 2264 body triangles; Leather Biker Gloves hides 568.
- **Vertex entry:** the count slot of a standard 0x37-byte vertex header holds W. Each vertex is a W-bit byte offset into the target vertex buffer (offset / stride = vertex index; stride 0x28 for the body, 0x34 for the head), then a full replacement vertex: position, normal, weights, bones, colour. UVs are kept.
  - Every offset is stride-aligned. Replaced vertices move 4–8 mm on average (max ~2.4 cm), which is what a chin/nose/ear variant should do.
  - Each block's bit total matches to the byte.
- Face shapes (chin/nose/ears) are vertex patches on the Head with an empty index entry.
- Hiding templates are a triangle-hide list plus a small body vertex patch, which tucks the body in at cuffs and neck.

**Type 5 = prop skeleton:** chunked LZX, then the same format as the dash skeleton. Sheep: 18 bones (body, head, 4 legs × 3, ears, tail), decoded to the last 2 bits. Unlike the avatar skeleton, these have non-identity bind rotations. Tool: skel_dec.py on the decompressed block.

**Output: avatar\glb\avatar_wave.glb** (glTF 2.0, 556 KB; avatar_glb.py)
- Parts: MaleBody (suit and gloves hiding applied: 734 of 2264 triangles visible), Head (Sharp Chin, Hooked Nose, Shaped Ears applied; baked face with M's colours), Swept from Left, High Top Sneakers, Male Suit and Tie, Leather Biker Gloves.
- 71-joint skin (dash skeleton 2), with u8 joints/weights and inverse bind matrices.
- Animation "Wave": 108 frames at 20.06 fps; per joint, translation = bind local offset + clip T, rotation = clip R.
- Checks: the structure self-check passes (accessor bounds, index ranges, weights sum to 255, joint ids < 71, single-parent tree). No external validator was run, since nothing was installed.
- Also: textured PNG frames wave_tex_000…090.png and the baked textures tex_*.png.

**Still open:**
- Exact meaning of manifest colours 5–8 and tint constant 27.
- Expression frame selection during animation (frame 0 is used).
- Shader specular (sampler 3).
- Composite prop clips: pairing type-5 rigs with their animations.

## 10. Phase 6e: expressions, props, shader constants

**Composite clip layout (FUN_927662d8, all clips use it; "plain" clips just have 0 prop bones).**
- Header at 0x48: 10 × u32, read as a bitstream. Fields: frames, fps (f32), avatar bones (71), prop bones (0/8/18), aux channel count (3), expression track count (5), then S0, S_expr, S_aux, total. Offsets are relative to 0x70.
- `[0, S0)` holds the avatar track (0xF6E table window + frame stream, section 6).
- `[S0, S_aux)` holds the prop track, in the same format with prop-bones records. It is present only when prop bones > 0.
- `[S_aux, S_expr)` holds the aux track: a 0x76-byte window with frames, count = 3, three 146-bit channels, then a frame stream.
  - It is identical in almost every clip, with constant base values (−0.097, 0, 0.025), (0, −0.143, 0) and (0.004, 0, −0.03). Only a few clips (e.g. Female Angry) animate it.
  - Probably eye-gaze or face offsets. **Not applied** to the avatar.
- `[S_expr, total)` holds the expression track (FUN_927648d8 / FUN_927639c0):
  - u32 frames and u32 n (5), then n pairs (u32 base, u32 width), stored in reverse order and padded to 0x30. Then per frame, n fields of width bits; value = base + bits.
  - Field order: mouth, brow L, brow R, eye L, eye R. Each value is a slice index into the face texture (mouth/eyes 14 slices, brows 5).
  - Examples: Wave blinks or smiles (eyes 0 → 13 → 4, brows 0 → 4). Sleep and sheep clips hold mouth 6 and eyes 8 (closed).
  - Head submesh with mean x > 0 = "L"; this L/R pairing is my inference.
- Checks: in every clip tested, the stream end equals the next section's start.

**Prop rigs ↔ prop tracks:**
- The type-5 rig is chunked LZX around the dash skeleton format. Unlike the avatar skeleton, its bind rotations are not identity; I treat them as model-space.
- The clip value is a **delta on the bind local transform**: t = lt + lq·T, q = lq·Q, with (lt, lq) = inv(parent bind) · bind.
  - For the avatar (identity bind rotations) this reduces to the section 8 rule.
  - Skinning: v' = Σ w · W_anim[b] · inv(W_bind[b]) · v.
  - Check: the sheep's legs, head and tail stay attached through the whole clip.
- **Placement (my inference):** the prop root rides on avatar joint 0 (pelvis). With that, the teddy sits against the shoulder and head while the avatar sleeps, and the sheep hops above the avatar's head ("counting sheep").
- Pairings:
  - TOC clip "Generic Sheep Interact" uses rig and mesh "Generic Sheep" (18 bones).
  - "TeddyBear Sleep Interact" uses "TeddyBear Sleep" (8 bones).
  - "Snore Sheep Interact" uses "Snore Sheep".
- **DashPack bundles** (`FFFE07DF00000006\Sleep_*_Loop.bin`) are complete STRBs: info (8), prop mesh (3), rig (5) and clip (1) in one file. Clip offsets are relative to the clip block.

**Shader constants (type-3 elements) across all 588 meshes:**
- 13–21: nine constants, only on the Head, default 0. These match the **nine manifest colours** one to one, filled in at runtime.
  - Slots 0–4 (skin, hair, lips, iris, brow) are confirmed visually. Slots 5–8 (000000, 0d0d0d, ffffff, 4265bc for M) are still unassigned. Likely candidates are eye shadow/liner, facial hair (it equals the hair colour), sclera and a makeup/accent colour, but this profile alone can't tell them apart.
- 22–24: three item tint colours, default 0, filled at runtime from the manifest item record (e.g. the Power Tee's ff94d614).
- 27: always 0 on all 632 meshes that have it, so it is a runtime-set value. Its meaning is unknown, and it has no visible effect with 0.
- **Specular:**
  - Standard meshes bind samplers (1, 2, 3). Sampler 3 is a 32² specular/gloss map, and on all of M's items it is black, so they are matte.
  - Shiny items (glasses, watches, earrings, rings; 114 meshes) use sampler set (1, 2, 4) instead. Sampler 4 is a reflection map, constant 25.x is the reflectivity (0.2–0.5) and constant 26 is the specular colour (e.g. 0.92 grey on "High and Tight" hair).
  - The GLBs therefore keep M's outfit matte, which is correct for these items.

**Outputs in avatar\scene\** (avatar_scene.py; env CLIP=…, PROP=… or PACKFILE=…):
- avatar_generic_wave.glb: Wave, now with per-frame expressions in the PNGs.
- avatar_generic_sheep_interact.glb: avatar plus 18-bone sheep.
- avatar_teddybear_sleep_interact.glb: avatar plus 8-bone teddy.
- avatar_sleep_sheep_loop.glb: the DashPack Sleep_Sheep_Loop bundle.
- Each has 6 PNG frames rendered with that frame's eye/brow/mouth slices.
- Every GLB passes my structure check: accessor bounds, single-parent tree, joints in range.
- glTF has no standard way to swap textures over time. So the GLB bakes frame 0's face and carries the per-frame expression track in `animations[0].extras.expression_track`, for an engine to apply.

## 11. Porting spec: reimplementing the decoders in C++ inside XeniOS

**Where the data is (user's `$SystemUpdate` folder from the Xbox support USB update):**

| File | Contents |
|---|---|
| `FFFE07DF00000002` (STFS) | `AvatarAssetPack.toc` (1282 records, all items, clips, rigs) and `AvatarAssetPackLegacyV1.toc` |
| `FFFE07DF00000006` (STFS) | DashPack: `Sleep_*.bin`, `SleepSelect_*.bin`, `SigninSleepiesIndex` (complete STRB bundles) |
| `dash.xex` (XEX2, LZX "normal" compression) | the two built-in 71-bone skeletons (VA 0x920f9588 / 0x920f97a8, 538 B each; use the second) and the reference decoder code at 0x92759000–0x9276C000 |
| User profile (console HDD, not in update) | avatar manifest: 9 colours at 0xFC, item records of 0x20 bytes (mask, asset ID, colours) |

Steps: STFS extract, then XEX decrypt/deblock + LZX (to get the skeleton blob; or ship the two 538-byte blobs' offsets and read them from the user's dash.xex at runtime).

**Primitives (all of these are needed):**
1. **Bit reader:** LSB-first over little-endian u32 words; `get(bitoff, n)` with n ≤ 32. Every bit-packed structure uses it.
2. **LZX decoder:** 32 KB window (15), libmspack semantics, chunk framing `[u32 csize, u32 out_off, u32 usize, data]` repeated until csize = 0.
   - Xenia already has an LZX implementation (used for XEX); reuse it with window 15 and reset per chunk.
3. **HCP channel:** f32 tol, f32 base[3], u6 width[3] (146 bits). Dequantise q[3]:
   - s = tol·(2, 2√6/3, √3)
   - y = by + qy·sy
   - z = bz + qz·sz + (qy odd ? sz/3 : 0)
   - x = bx + qx·sx + ((qy ^ qz) odd ? sx/2 : 0)
4. **Quaternion log → quaternion:** q = (sin|v|·v/|v|, cos|v|).
5. **DXT1/DXT5 decode** (or upload directly as BC1/BC3 on Metal). Texture bytes are 16-bit word-swapped and linear, not tiled.
6. **11:11:10 signed normal** and **half-float UVs**.

**TOC:** see section 1. **The blob for record i is stored at record i+1's (offset, size).** Asset ID → record index is the first u16 of the ID.

**STRB container:** "STRB" magic, then a block list from 0x3C (walk: block type, size, data offset). Block types:

| Type | Contents |
|---|---|
| 8 | info, 15 bytes |
| 3 | mesh |
| 2 | face texture |
| 4 | patch |
| 7 | tint palette |
| 5 | prop rig |
| 1 | clip |

**Mesh (3):** LZX payload. Contents: 0x30 header (u32[5] submeshes, u32[6] textures); per submesh a 0x21-byte header, then nelem × 0x18 elements, a vertex block and an index block; then the textures.
- **Elements:** type 1 = sampler (id, texture, UV set, address mode); type 3 = constant id plus float4.
- **Vertex block:**
  - The header is 0x37 bytes. The vertex stream starts at bit 0x1B2.
  - Per vertex: HCP position, 32-bit normal, 4×u8 weights (sum 255), 4×u8 bones, ARGB colour (AO), then fmt × 2 half UVs. Field widths come from the header.
- **Index block:** u32 n, u16 bias, u16 width, packed values; end = (n·w + 0x47) / 8.

**Skeleton (dash blob / type-5 rig after LZX):** u32 count, a T channel at bit 0x20, an R channel at bit 0xB2, then from bit 0x144 per bone: u8 parent (0xFF = root), quantised T, quantised R (log). Values are model-space.

**Clip (1):** sections as in section 10; per-frame data is addressed directly (frame f at f·bpf), so random access is free and no keyframe search is needed.
- Avatar/prop local = bind_local ∘ (T, exp(R)), followed by FK and LBS. Sample by lerp/slerp between adjacent frames at fps.

**Face (2):** LZX, then a texture header and slices. At runtime, composite these masks into the Head's atlas slots (UV sets 2/3/4):

| Texture | R | G | B | A |
|---|---|---|---|---|
| Eyes | iris | – | sclera | coverage |
| Mouth | lips | teeth | – | coverage |
| Brows | brow colour | – | – | coverage |

The slice comes from the clip's expression track.

**Patch (4):** list of 0x20-byte entries (u32 count, u32 target buffer size, selector, namespace, 0, W).
- Index entry: count × W-bit triangle ids to drop.
- Vertex entry: a vertex header at entry+0x1C, then per vertex a W-bit byte offset into the target vertex buffer (divide by the stride: 40 for body, 52 for head) plus a full replacement vertex, keeping the target's UVs.
- Apply face shapes to the Head and hiding templates to the body **before** upload.

**Tint palette (7):** u32 n, 3 × (ARGB default, u32), then n × 3 RGB presets.

**Shading:** diffuse × lerp(1, tint, mask.R) for items; body/head tint = skin colour, hair tint = hair colour; spec map on sampler 3; reflection map on sampler 4 with constant 25 strength and constant 26 colour.

**Suggested C++ module split for XeniOS:**
- `avatar/bitreader.h`
- `lzx` (reuse Xenia's)
- `avatar/toc.cc`
- `avatar/strb.cc`
- `avatar/mesh.cc`
- `avatar/skeleton.cc`
- `avatar/clip.cc`
- `avatar/face.cc`
- `avatar/patch.cc`
- `avatar/compose.cc` (manifest → parts list → patches → baked face)
- `avatar/render_metal.mm`

The Python reference in this folder maps one to one: lzx.py, toc_parser.py, strb_blocks.py, mesh_dec/vtx/obj/tex.py, skel_dec.py, clip_dec.py, face_tex.py, patch_dec.py, and avatar_glb.py/avatar_scene.py for compose and render.

**Validation targets for the port:**
- Every stream end must equal its section end to the byte.
- Weights sum to 255.
- Patch offsets are stride-aligned.
- Reproduce `avatar\scene\*.png` frames.

**Still open:**
- Manifest colour slots 5–8 (needs a second profile with different eye shadow, facial hair and makeup settings).
- Constant 27.
- The 3-channel aux track.
- Prop attachment point (pelvis assumed).
- avatarcore.xex and avatarsyscore.xex (from the console HDD) for the runtime's own composition order and sign-in behaviour.

## 12. Phase 7: console dump (M's console, read via Aurora FTP by M)

**What was dumped** (`Documents\XeniOS-avatar-research\console_dump`, 201 files, 322 MB, treated as read-only):

| Folder | Contents |
|---|---|
| `System\` (flash, 37 files, 13 MB) | xam/dash/signin/hud/... XEXs, fonts, crl/dae/secdata/extended/fcrt .bin. I didn't open the security-data .bin files. |
| `SysExt\20446700\` (143 files, 61 MB) | SystemExtPartition dashboard modules (dash, AvatarEditor, Guide.*, xzp resources) + `system.manifest` |
| `SysExt\Content\...\FFFE07DF\00008000\` | the four FFFE07DF packages (avatar asset pack etc.) |
| `SysExt\20417f00`, `2506fd00`, `32000100` | Zune, PlayReady, XNA launcher |
| `Hdd1\Content\...\FFFE07D1`, `FFFE07DF` | profile/title content, caches (XlfsUploadCache.dat 150 MB) |

- The console runs **dashboard 2.0.17511** (dash/xam execution headers). The update on G:\ is 17559. 105 files are identical to the update; 80 differ, all because of the version: the SysExt modules, the asset packages and everything in flash.
- No KV, keyvault, fuse or NAND files are in the dump.

**avatarcore.xex / avatarsyscore.xex do not exist on this console.**
- No file of either name is in any dumped folder.
- They're absent from the SystemExt `system.manifest`, which lists all 145 modules of that partition.
- xam (17511 and 17559) names them only in a table of optional modules, together with cert.xex, playto.xex, xlrc.xex, Xam.DataCenterAgent, Xam.LiveMessenger, musicplayer, xgi and uvbase. xam resolves those modules through `\Device\Harddisk0\SystemExtPartition` and `\Device\Harddisk0\SystemAuxPartition`.
- xam has no embedded XEX2 images (no `XEX2` magic inside the unpacked image) and no `\SystemRoot\avatar*` path. It references the STRB GUID 5 times but holds no STRB blobs.
- **Conclusion:** on 17511/17559 the avatar runtime is the avatar library statically linked into dash.xex (decoded in sections 6–11) and into **AvatarEditor.xex**. AvatarEditor has its own copy of the library, its own clips and the colour palettes. The two module names look like leftovers from older dashboards. The only remaining place to check is the console's `SystemAuxPartition`; Aurora's FTP may not show it, and the manifest suggests it won't hold them.

**New tool:** `xexbasic.py` unpacks "basic"-compressed XEXs (comp = 1: data/zero-fill blocks). AvatarEditor.xex and Guide.AvatarMiniCreator.xex use it. Outputs are in `pe2\`: AvatarEditor_17559.pe (54.7 MB), AvatarMiniCreator_17559.pe, xam_17511.pe.

### Answers to the open questions

**1. Manifest colour slots: solved.** AvatarEditor holds a 10-entry palette table at VA 0x92051F30: (pointer to ARGB swatch list, count) pairs. Entry k is the swatch list for manifest colour slot k. All nine of M's colours appear in exactly the palette of their own slot (a check you can repeat).

| Slot | Meaning | Palette (VA, count) | M's value |
|---|---|---|---|
| 0 | skin | 0x92051A88, 18 | e6bc8e |
| 1 | hair | 0x92051B00, 27 (shared hair palette) | 0d0d0d |
| 2 | lips | 0x92051E68, 27 | b56157 |
| 3 | eyes (iris) | 0x92051DB8, 18 | 5b351e |
| 4 | eyebrows | 0x92051B00 (hair palette) | 1f120b |
| 5 | eye shadow | 0x92051E00, 26 (purples/pinks/white/black) | 000000 |
| 6 | facial hair | 0x92051B00 (hair palette) | 0d0d0d |
| 7 | facial feature colour 1 | 0x92051D48, 27 | ffffff |
| 8 | facial feature colour 2 | 0x92051D48, 27 (same palette) | 4265bc |
| (9) | skin, basic mode subset | 0x92051AD0, 12 | n/a |

- The editor's category strings match this list: Skin, Hair, Lip, Eye, Eyebrow, Eye Shadow, Facial Hair and Facial Feature Color. Facial Feature is the editor's "TwoColourButton" (two colours).
- Slots 7/8 therefore tint the two-colour face layers, i.e. the head's extra layers 1/5 (masks 0x10000/0x40000, which M doesn't wear).
- A second table at 0x92051F80 lists basic-mode short palettes (lips 21, eyes 15).

**2. Shader constant 27:** still open. It is 0 in every asset, and neither the editor nor xam carries strings for it. Answering it needs the editor's or dash's draw code (Ghidra, VMX), not new files.

**3. Aux 3-channel track:** still open. Its values are identical in AvatarEditor's 35 clips too, so it is not clip-specific. It needs the sampler's consumer in dash (FUN_92764ea8's caller).

**4. Prop attachment:** still inferred (avatar joint 0). AvatarEditor has one more prop bundle, "Controller" (mesh + 5-type rig of 92 bytes + a 132 KB clip). It can be exported with `avatar_scene.py` once its blob is cut out; a hand-held controller would make the attachment point easy to check by eye. Not done yet.

**5. Runtime composition order and shaders:** no separate runtime module exists, so this has to come from dash/AvatarEditor code.

**6. Head L/R:** still inferred.

**Sign-in walk and bone names:**
- **No bone names anywhere.** dash, xam and AvatarEditor only contain Kinect body-part labels ("Left Upper Arm", …), not avatar joints. The joint names in skel_*.json stay mine.
- **AvatarEditor embeds 36 named clips** plus that prop bundle, all 71-bone and in the known clip format. Names come from its `*.MsLiveAvatarAsset` table:
  - walk-on/turn set: Turn_{Left,Right}_Cross_To_{Back,Front}, Turn_{Left,Right}_Run_Off, Run_On_Turn_{Left,Right};
  - idles: idle_n_wave, idle_n_wave_offscreen, idle_n_look_left/right/right_02/up/up_and_behind;
  - purchase celebrations: purchase_n_raise_arms, male fist shake/pump, female hop clap/dance;
  - closet: closet_spin(_mirrored), closet_balance_left(_into/_outof), closet_examine_{headgear,upper_body,lower_body,shoes};
  - creator: creator_pick_me(_float/_intofloat/_outoffloat), creator_floating_celebrate.
- The Run_On / Run_Off / Turn clips are the closest thing to an "avatar walks on" animation. The sign-in walk itself is not in any dumped file.

**Addendum (M's hint: the runtime may be in xam): confirmed.** xam.xex (17511, unpacked to pe2\xam_17511.pe, base 0x815F0000) contains its own copy of the avatar library:
- **Both built-in skeleton blobs**, byte-identical to dash's: VA 0x81633B20 (blob 1) and 0x81633D40 (blob 2).
- **The STRB loader**: "STRB" at 0x816331B8 and its error strings at 0x816331BC / 0x816331EC.
- **The same code**: 76 of 304 64-byte code windows from dash's avatar library (0x92759000–0x9276C000) appear verbatim in xam. The rest differ by relocated branch targets, as expected for the same source linked at a different address.

So xam is the system-side avatar runtime that games reach through xam's XAvatar* exports (by ordinal; xam carries no export names). That is the code avatarcore/avatarsyscore would have held on older dashboards.

**For XeniOS:** a title that calls the XAvatar* APIs needs either:
- the real xam's code (LLE), or
- an HLE implementation of those ordinals built on the decoders in this folder, which match xam's library.

Next step: map xam's XAvatar export ordinals (`dash_import_ordinals.txt` method, or Xenia's xam export table) to these functions in Ghidra.

## 13. Boot animation (bootanim.xex): can users pick it?

**Where it is:** in the update package `$SystemUpdate\su20076000_00000000` (STFS), file `$flash_bootanim.xex` (397 KB, LZX). The console's flash has the same module as `System\bootanim.xex`. Unpacked image: `pe\bootanim.pe` (639 KB, base 0x98000000).

**What it is:**
- A small stand-alone DLL: `bootanim.dll`, module flags 0x9 (title + DLL).
  - It has no entry point (PE entry RVA 0, no XEX entry header) and no exports.
  - The kernel starts it at boot by its own mechanism. A 12-byte `.XBMOVIE` section (0, 0x1800, 0x1800) is the likely hook descriptor.
- **Imports xboxkrnl only:** 109 ordinals, no xam.
- **Statically linked:** D3D9, XAUD (XAudio), XAPILIB and LIBCMT, all 17559.

**Size:**

| Part | Size |
|---|---|
| `.text` | 304 KB, 661 functions (.pdata), most of it the D3D9 runtime |
| `.rdata` | 46 KB, holding 17 embedded Xenos shader microcode blobs |
| `.data` | 131 KB, with only ~3,000 plausible floats (~12 KB of tables) |

**Scene data:**
- No meshes or textures in any container format: no STRB, XPR, DDS, PNG or XUI. Texture names (`GlwTex1..6`, `ScrTex`, `TextureMapSampler0/1`) and light constants (`dirLights`, `spotLights`, `vLightDir`, `mLightProj`) show that glow textures, geometry and motion are built in code from small float tables.
- The scene does **not** reuse the avatar STRB format.

**Audio:** one XEX resource `audio`: RIFF/WAVE, format 0x165 (XMA), 48 kHz, 137 KB `data` with a `seek` chunk.

**Two routes for XeniOS, with effort estimates:**

| | (a) Run bootanim itself in the emulator before the launcher | (b) Decode and redraw natively |
|---|---|---|
| Work | Load the user's `$flash_bootanim.xex` from the imported `$SystemUpdate`; reproduce how xboxkrnl starts it (find its start routine: `.XBMOVIE` and the thread it creates); make sure Xenia's kernel HLE covers its 109 ordinals (mostly memory/threading, Vd* graphics, XMA/XAudio, which Xenia already implements for games); run it for its duration, then hand over to the launcher UI. | Reverse the app code (~100–200 non-D3D functions) in Ghidra; translate the 17 Xenos shaders offline with Xenia's shader translator to MSL; extract the float tables; re-implement the timeline in Metal; decode the XMA audio (Xenia's XMA decoder / ffmpeg) to PCM at import time. |
| Effort | **~3–6 days**, mostly the start/stop hook and any missing ordinals. Low art-fidelity risk, since it is the real code. | **~3–5 weeks**, with fidelity risk (timing, glow and post-process passes). |
| Runtime cost | needs the JIT/interpreter and GPU emulation up before the UI. Fine on TrollStore JIT builds, slow without JIT. | none at boot |
| Version choice | any `$SystemUpdate` the user imports supplies its own bootanim.xex, so "pick the boot animation" means "pick which imported update to run it from" | needs a separate decode per dashboard version, if the scene ever changed |

**Recommendation:** route (a). Add a setting "Boot animation: Off / From imported system update". Fall back to Off when there is no JIT. Keep route (b) only as a fallback for non-JIT devices, perhaps as pre-recorded video plus decoded audio captured from route (a).
