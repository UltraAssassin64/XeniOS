# Xbox 360 avatar asset formats: Python reference decoders

These are reference implementations for porting avatar support into XeniOS: TOC, STRB, LZX, meshes, textures, skeleton, clips, face layers, patches and props. They are Python 3, standard library only.

**Code only.** This folder contains no Microsoft data: no packages, XEX/PE images, extracted assets, exported meshes or textures, or skeleton tables. The scripts read everything from the user's own `$SystemUpdate` folder (from Xbox Support, "Copy to a USB flash drive").

## Where to start
- `docs/PHASE4_REPORT.md` holds the format write-up. **Section 11 is the C++ porting spec.** Section 12 covers the console dump findings: colour slots, and the avatar runtime living inside xam.
- `test_vectors.py <$SystemUpdate> [avatar_manifest.bin]` prints the values a port must reproduce:
  - TOC counts;
  - manifest resolution;
  - Wave clip frame count and frame-0 quaternion sums;
  - MaleBody, Head and Male Suit and Tie vertex/triangle counts and position sums;
  - texture sizes and formats.
- `test_vectors_17559.txt` is the expected output for dashboard 17559, with the manifest lines removed.

## Module map
| Python | Role | Planned C++ |
|---|---|---|
| `lzx.py` | LZX decoder (libmspack semantics); window 15 for assets, 20 for XEX | reuse Xenia's LZX |
| `scan_lib.py` (`Stfs`) | STFS (CON/LIVE) package reader | reuse Xenia's STFS |
| `xexlzx.py`, `xexbasic.py` | unencrypted XEX2 unpack (LZX "normal" / "basic") | reuse Xenia's XEX loader |
| `toc_parser.py` | AvatarAssetPack.toc. **The blob for record i is at record i+1's (offset, size).** | `avatar/toc.cc` |
| `strb_blocks.py` | STRB container block walker | `avatar/strb.cc` |
| `mesh_dec.py`, `mesh_vtx.py`, `mesh_obj.py`, `mesh_tex.py` | type-3 mesh: submeshes, elements, vertices, indices, DXT textures | `avatar/mesh.cc` |
| `skel_dec.py` | built-in 71-bone skeleton (dash/xam blob) and type-5 prop rigs | `avatar/skeleton.cc` |
| `anim_decode.py`, `anim_sample.py`, `clip_dec.py` | type-1 clips: avatar, prop, aux and expression tracks | `avatar/clip.cc` |
| `face_tex.py` | type-2 face textures (eyes, brows, mouth tint masks) | `avatar/face.cc` |
| `patch_dec.py` | type-4 patches (face shapes, clothing hiding templates) | `avatar/patch.cc` |
| `resolve_manifest.py` | profile avatar manifest → TOC items | `avatar/compose.cc` |
| `avatar_scene.py` | full composition → skinned, textured, animated glTF and PNG frames | `avatar/compose.cc` and renderer |
| `avatar_glb.py`, `avatar_build.py` | earlier versions of `avatar_scene.py` (use `avatar_scene.py`) | n/a |
| `mesh_export.py`, `mesh_render.py`, `mesh_extract2.py`, `anim_parser.py`, `anim_heads.py` | inspection and export helpers | n/a |
| `exploration/` | one-off investigation scripts; may need the core modules on `sys.path` | n/a |
| `ghidra_scripts/` | Ghidra helpers used on the unpacked dash image | n/a |

## Data the scripts expect but that is not included
- **Skeleton JSON:** `avatar_*.py` read `skel_920f97a8.json`. To make it:
  1. Unpack `dash.xex` with `xexlzx.py` (flash dash) or `xexbasic.py`. The image base is 0x92000000.
  2. Save the 538 bytes at VA 0x920F97A8 (file offset 0xF97A8) as `skel_920f97a8.bin`. xam.xex has the same bytes at VA 0x81633D40.
  3. Run `skel_dec.py skel_920f97a8.bin`. It writes `skel_920f97a8.json`.
- **Avatar manifest:** the `XPROFILE_GAMERCARD_AVATAR_INFO_1` payload from the user's profile.

## Rules these tools follow
- They only read their inputs and never write into the `$SystemUpdate` folder.
- Run Python with `-I` when reading extracted files.
