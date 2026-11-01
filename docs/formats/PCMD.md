# PCMD — polygon model (.PC, .PC2, .XXX)

Parser: `formats/include/f99/formats/pcmd.hpp` (`f99::formats::PcmdModel`). Exporter: `f99-model-export`.
Tests: `tests/test_pcmd.cpp` (synthetic + all 59 PCMD files on the CD).

All values little-endian. "fixed" = signed 16.16 fixed point (`i32 / 65536`).
Confidence: **C** confirmed (holds on every file, cross-checked), **S** strong hypothesis, **U** unverified.

## Where PCMD files live (CD)

| Location | Content |
|---|---|
| `DATA/PLAYER/MODELS/HMLSH.BIG` | player LODs `shi/hig/med/low/slo.xxx`, shadow casters `shhig/shmed.xxx` (skinned, 15 joints) |
| `DATA/PLAYER/MODELS/{CL,CWC,EFA,ESL,GEN1,GEN2,GEN3}.BIG` | `trophy.pc` + `trophy.fsh` per competition |
| `DATA/STADIUM/{CLASSIC,TROPHY,WORLD}.BIG` | more `trophy.pc` + `trophy.fsh` |
| `DATA/STADIUM/<STAD>/<STAD>___D.PC`, `___N.PC` | stadium bowl, day / night (see STADIUM.md) |
| `DATA/STADIUM/PITCH__D.PC`, `PITCH__N.PC` | pitch surface (1 mesh, 88 polygons) |
| `DATA/STADIUM/ADBD__SD/SN/_D/_N.PC` | advertising boards |
| `DATA/BE/MODELS2.PAK` (RefPack'd BIGF) | `net*.pc`, `innet*.pc`, `netshado.pc`, `cflag.pc`, `3darrow.pc`, `arroshad.pc`, `arrowshad.pc` |
| `DATA/BE/3DARROW.PC2` | older/alternate copy of the 3D player arrow |

There is **no 3D ball**: the game loads 12 sprite frames `bl00`…`bl11` (+ shadow `bsha`) from
`DATA/BE/MISC*.FSH` — `FUN_00402418` in `FIFA99.EXE` loops `sprintf("bl%.2d", i)` for `i < 12` (C).

## Layout

```
"PCMD"  u32 version (0x100)  char exporter[20]  u32 headerFlag
"MATR"  u32 count  Material[count]
"NODE"  u32 count  Node[count]
[optional trailer "\0cRC" u32]      // loose CD files; also on .BAT/.SHD files — a tool checksum (U)
```

| Field | Size | Notes | Conf |
|---|---|---|---|
| version | u32 | always 0x00000100 | C |
| exporter | char[20] | `SOFTIMAGE` or `STADEX` (players, `cflag.pc`) | C |
| headerFlag | u32 | 1 on skinned models (players, arrows), 0 otherwise | S |

### Material (16 bytes)

| Off | Type | Meaning | Conf |
|---|---|---|---|
| 0 | u32 | 1 = textured, 0 = flat (5 materials, all with empty or `Z0`/`Z4` names on shadow models) | S |
| 4 | u8[4] | flat colour, R,G,B,0 (e.g. 7F7F7F) | S (order U) |
| 8 | char[8] | texture tag = 4-char FSH directory tag (FSH tags are space padded: material `cl` ↔ FSH `cl  `) | C |

### Node (76-byte header + type-specific body)

| Off | Type | Meaning | Conf |
|---|---|---|---|
| 0 | u32 | type: 0 null, 1 mesh, 2 joint (skin carrier) | C |
| 4 | char[20] | name | C |
| 24 | i32 | parent index (-1 root) | C |
| 28 | i32 | next sibling (-1) — used on mesh siblings | S |
| 32 | i32 | child; on joints = next joint of the same Softimage chain | S |
| 36 | fixed[3] | scale (1.0; one node 1.216) | C |
| 48 | fixed[4] | rotation quaternion x,y,z,w (identity, 90° on arrow chains; **all zero on player joints**) | C |
| 64 | fixed[3] | translation in parent frame; on joints the bone offset along the parent's +X | C |

Body for **type 1 (mesh)**:

```
u32 vertexCount, fixed[3] position[vertexCount]       // node-local; 0 for skinned meshes
u32 polygonCount, Polygon[polygonCount]
Polygon: u32 textured, u32 vertexColors, u32 material, u32 cornerCount (3|4), Corner[cornerCount]
Corner:  u32 vertex, fixed u, fixed v, u8 rgba[4]
```

| Field | Meaning | Conf |
|---|---|---|
| textured | 0 only on flat shadow/pole polygons (157 of 21,450 polygons) | S |
| vertexColors | corner RGB carries prelit colour: all 4,687 polygons with 0 have RGB 0 on every corner; 16,725 of the 16,763 polygons with 1 have non-zero RGB | C |
| material | index into MATR, always in range | C |
| corner rgba | R,G,B + flag byte (0xFF on every player-model corner, 0 elsewhere) | S |
| u, v | 0..1 (observed −0.021…1.029, i.e. slight wrap), origin top-left, matches FSH top-down rows (verified visually on textured previews) | C |

Body for **type 2 (joint)**: `u32 count, Weight[count]`, Weight = 24 bytes:

| Off | Type | Meaning | Conf |
|---|---|---|---|
| 0 | fixed[3] | vertex position in this joint's frame | C |
| 12 | u32 | mesh node index (always a type-1 node) | C |
| 16 | u32 | vertex index within that mesh | C |
| 20 | fixed | influence in percent; influences of a vertex sum to 100.0 (every vertex of every skinned mesh except two `low.xxx` vertices at 25 %/75 %, an exporter slip) | C |

Skinned meshes have `vertexCount = 0`; their vertex count is `1 + max(weight.vertex)`, and every
corner index is covered by weights. Max influences per vertex: 3 (players), 2 (arrows).
Linear blend: `v = Σ (percent/100) · (R_joint · position + t_joint)` — verified because vertices shared
by two joints of one chain coincide exactly (rigid fit residual 0.0) in the bind configuration.

Type 0 (null) has no body.

## Player models (`*.xxx`)

15 joints in fixed order (all LODs share the same bone lengths), then mesh nodes:
`TorsoChn, LowerTorso, UpperTorso, Neck, Head, LUpperArm, LLowArm, RUpperArm, RLowArm, RThigh,
RLowLeg, RFoot, LThigh, LLowLeg, LFoot` (names carry Softimage suffixes like `_1_2`).
Mesh nodes: `torso…` (body) plus **alternatives** selected at runtime — hair styles
(`hair, shaved, dread, long` + `…w/n/b` variants), hand shapes (`closed_/open_/pointing_` and
goalkeeper `gk_` hands). The exporter's default part set is torso + first hair + closed hands.

The stored joint transforms do not describe a usable rest pose (quaternions all zero, translations
only along +X, no positions for the Neck/arm/leg chain roots). The pose comes from animation clips —
see ANIM.md for the rig (parents, chain-root offsets, quaternion convention). The neck chain root
offset (64.77, 0, 0) in the UpperTorso frame was recovered from the skin data (test_anim re-derives it).

Player material tags (`h…` high, `m…` medium, `l…` low) resolve against
`PLAYER/TEXTURES/SKIN.FSH`/`SKINSW.FSH` (arms, legs, hands — SKINSW decodes skin-toned, SKIN.FSH
decodes bluish: per the textures area the game likely swaps a skin palette at runtime, U),
`PKnnn.FSH`/`GKnn.FSH` (kit: `hrsv`, `hslv`, `hjfr`), `COMMON.BIG:cleat.fsh` (`hclt`). `hifa` (face),
`hjbx`, `hllg`, `hulg` exist in no FSH on the CD — they are composed at runtime (U).

## Units and axes

Y up (C: standing animations put every foot vertex on y ≈ 0 and the head at y ≈ 426).
A standing player is ~426 units tall including hair; mapping to metres is unknown (≈4.2 mm/unit if 1.8 m, U).
Stadium units differ: the pitch mesh spans 47.5 × 61.8 units, stadium bowls ~130 × 160 × 30 (U).

## Evidence / validation

- All 59 PCMD files parse with zero unexplained bytes; all corner indices, material indices and
  weight mesh references in range (test_pcmd).
- All 59 export to glTF 2.0 with 0 errors / 0 warnings in the Khronos glTF validator.
- Previews (orthographic, textured CPU raster) of player LODs, MANC/GEN1 stadiums, trophies, net,
  corner flag and arrow inspected visually; player glTF animations re-rendered in Blender 5.2 (glTF importer, skin + actions) match.

## Open questions

- Corner flag byte (0xFF vs 0) and material `type` semantics beyond "flat vs textured".
- Whether prelit colours modulate 1× or 2× (previews use 1×, stadiums look dark).
- Exact `\0cRC` checksum algorithm.
