# XeniOS avatar research: handoff

Updated 2026-12-10.

**Status (2026-12-11):** console dump analysed (report section 12). `avatarcore.xex` and `avatarsyscore.xex` do not exist on M's console (dash 2.0.17511) or in its system manifest. The runtime is the avatar library linked into **xam.xex** (system side, behind the XAvatar* exports: skeletons at VA 0x81633B20/0x81633D40, STRB loader at 0x816331B8), plus copies in dash.xex and AvatarEditor.xex.

## Where things are
- **This folder** (durable copy, 434 MB, 1,072 files): `%USERPROFILE%\Documents\XeniOS-avatar-research`.
- **Working copy:** `<scratch folder>`, the same contents. It may be cleaned by Windows; this folder is the one to keep.
- **Main write-up:** `PHASE4_REPORT.md`. Sections 1–9 cover the formats. Section 10 covers expressions, props and shader constants. **Section 11 is the C++ porting spec for XeniOS.**
- **Sources (read only, never modified):**
  - `G:\SystemUpdate_17559_USB\$SystemUpdate`:
    - `FFFE07DF00000002`: AvatarAssetPack.toc
    - `FFFE07DF00000006`: DashPack sleep bundles
    - `dash.xex`: skeletons and the reference decoder
  - `H:\345147\xbox usb backup`: M's only Aurora USB copy. Strictly read-only.

## Folder map
| Path | What |
|---|---|
| `*.py` | Python (stdlib only) reference decoders. See the module map below. |
| `stfs_extract\` | Files extracted from the update's STFS packages. |
| `profile_extract\` | M's current profile, including `avatar_manifest.bin`. |
| `hbackup\profile_old\` | Old profile from the H: backup (M's own data; no KV/NAND/keys). |
| `pe\` | LZX-unpacked XEX images (dash_flash.pe etc.). |
| `gh\` | Ghidra project `avatar2`, scripts and decompile dumps (`dump_*.txt`). |
| `avatar\glb\`, `avatar\scene\` | Exported GLBs and PNG frames: Wave, Sheep Interact, Teddy Sleep, Sleep_Sheep_Loop. |
| `mesh2\export\`, `face\` | OBJ/PNG exports of individual assets and face textures. |

## Module map (Python to planned C++)
| Python | Planned C++ |
|---|---|
| `lzx.py` | reuse Xenia's LZX |
| `toc_parser.py` | `avatar/toc.cc` (blob for record i sits in record i+1) |
| `strb_blocks.py` | `avatar/strb.cc` |
| `mesh_dec.py`, `mesh_vtx.py`, `mesh_obj.py`, `mesh_tex.py` | `avatar/mesh.cc` |
| `skel_dec.py` | `avatar/skeleton.cc` (also type-5 prop rigs) |
| `anim_sample.py`, `clip_dec.py` | `avatar/clip.cc` (avatar, prop, aux and expression tracks) |
| `face_tex.py` | `avatar/face.cc` |
| `patch_dec.py` | `avatar/patch.cc` (face shapes and hiding templates) |
| `avatar_glb.py`, `avatar_scene.py` | `avatar/compose.cc` and the renderer |

To regenerate an export:

```powershell
python -I avatar_scene.py <toc> profile_extract\avatar_manifest.bin <out>
```

Set environment variables to pick the animation: `CLIP` and `PROP` for an animation in the TOC, or `PACKFILE` for a DashPack bundle.

## Decoded and verified
- TOC, STRB container and LZX.
- Meshes, embedded textures and the 71-bone skeleton (from dash.xex).
- Clip tracks:
  - avatar track;
  - prop track;
  - 3-channel aux track (unused);
  - 5-field expression track: mouth, brow L/R, eye L/R.
- Face textures (tint masks), with face shapes and hiding templates (type 4) applied.
- Tint palettes (type 7) and prop rigs (type 5).
- Shader constants:
  - 13–21: the nine profile colours;
  - 22–24: item tints;
  - 25/26: reflectivity and specular colour;
  - sampler 3: specular map; sampler 4: reflection map.

## Open questions
1. ~~Profile colour slots 5–8~~ **Solved** from AvatarEditor's palette table: 5 = eye shadow, 6 = facial hair, 7/8 = the two facial-feature colours (section 12).
2. Shader constant 27 (always 0 in the asset files).
3. The 3-channel aux track: probably eye gaze or face offsets.
4. Prop attachment point. I assumed avatar joint 0 (pelvis); check against the runtime.
5. Runtime composition order, sign-in walk/idle behaviour, and the real shaders.
6. Which head half is left or right for the expression track (currently: mean x > 0 = L).

## Console dump (done)
- M's dump: `console_dump\` (read-only; 201 files, 322 MB; dash 2.0.17511).
- New tool: `xexbasic.py` for basic-compressed XEXs. Unpacked images are in `pe2\`.
- Next leads:
  - AvatarEditor's 36 named clips and the "Controller" prop bundle (check prop attachment on a hand-held prop).
  - Ghidra on AvatarEditor or dash draw code for constant 27, the aux track and shader order.
  - Aurora FTP: whether a SystemAux partition is visible (unlikely to hold the modules).

## Original plan for the dumps (kept for reference)
- Put `avatarcore.xex` and `avatarsyscore.xex` in a new folder, e.g. `dumps\`. Do not touch the originals.
- Unpack them with `xexlzx.py` (same method as dash).
- Load them into Ghidra the same way as dash (raw BinaryLoader, `PowerPC:BE:64:A2ALT-32addr`, `gh\scripts` pre/post scripts).
- Search for:
  - the manifest colour offset 0xFC;
  - the shader constant ids 13–27;
  - the reads of the aux track and prop attachment.

## Rules that still apply
- G:\ and H:\ are read-only.
- Upload nothing.
- No key material in reports.
- Mask the XUID.
- Leave status-message text out of reports.
- Install nothing without asking.
