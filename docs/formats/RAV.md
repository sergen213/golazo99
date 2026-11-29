# RAV — FIFA 2001 skinned model (`DATA/PLAYER/PLAYER.BIG`, `HEAD.BIG` on the FIFA 2001 PC disc)

Parser: `formats/src/rav.cpp` (`f99::formats::RavModel`). Read for model packs such as the FIFA 2001 referee
(docs/MODELS.md). Not a FIFA 99 format. Decoded from the files alone; FIFA 2001's executable was not
analysed. Little-endian. Offsets are absolute file offsets. "Confirmed" means checked on every mesh of
`hbody`, `mbody`, `lbody`, `harms`, `mhead`, `hhead*` and `?hair*`: vertex and corner counts agree, every index is in
range, and the decoded meshes render as a complete player.

## Header

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 4 | offset of the pointer table: u32 offsets of every pointer field, to the end of the file (the loader relocates them) | confirmed |
| 4 | 8 | texture count, offset of u32 offsets to NUL-terminated FSH tags (`hjfr`, `hifa`, …) | confirmed |
| 12 | 8 | count (= texture count), offset of zero words | unknown |
| 20 | 8 | count (texture count + 1), offset of 16-byte records (floats, an RGBA byte quad) | unknown, unused |
| 28 | 8 | chunk count, offset of chunk records: u32 name offset, u32 type (0 skeleton, 1 mesh), u32 offset | confirmed |

## Skeleton chunk (type 0, name `obj`)

`u32 bone count, u32 offset A, u32 offset B, …`. A: per bone 52 bytes = `i32` parent delta (0 = root,
otherwise parent = bone + delta) and the inverse bind matrix: 3x3 rotation rows, then the translation,
for row vectors (`bone = model · R + t`), so the bone's model-space origin is `−R t`. B: per bone 48 bytes, the
parent-relative bind transform in the same layout (bone k's translation lies along its parent's +x: bones run
along +x). The player files share one 38-bone skeleton: 0 root, 1 pelvis, 2 chest, 3 neck, 4 head, 5–8 left
clavicle, upper arm, forearm, hand, 9–12 the right arm, 13–16 left thigh, shin, foot, toes, 17–20 the right leg,
21–37 face bones under the head. Model space: y up, the player faces +z, his left is +x, the pelvis at the origin,
the soles at y ≈ −62.

## Mesh chunk (type 1)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | 1 |
| 4 | 4 | geometry offset |
| 8 | 4 | skin stream offset |
| 12 | 4 | weight table offset (f32; 0 when every vertex has one bone) |
| 16 | 4 | offset of a byte table (unknown; not needed to draw) |
| 20 | 8 | triangle group count, offset |
| 28 | 24 | bounding box min xyz, max xyz |
| 52 | 8 | bone count, offset of the u16 bones the mesh uses |

Geometry: `u32 vertex count, positions (3 f32 each, model space), u32 count, normals, u32 corner count,
u32 1, offset (→ 0xFFFFFFFF), u32 1, offset → {u32 corner count, offset of u, v f32 pairs}`. UVs are top-down
(v = 0 is the first FSH row).

Triangle group (16 bytes): `u32 0, u32 index count, offset of u16 corner indices (triangle list), offset of
the material → {u32 1, offset → {u32 1, u32 texture index}}`.

Skin stream (bytes): repeated `{influences n (1..4; 0 ends the stream), section count, sections}`; a section is
`{group count, n bone indices, groups}`; a group is `{vertex count V, h1, h2, …}`, where `hk` vertices have
k corners each and the list ends once the h sum reaches V. Each group with n > 1 takes the next n − 1 weights
from the weight table (the bones in section order; the last bone gets the rest of 1). Vertices are numbered
in stream order and their corners follow each other in the same order, so a vertex with k corners owns the
next k corner indices.
