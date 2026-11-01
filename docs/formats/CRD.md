# CRDl crowd/ambience descriptors (.CRD)

Parser: `formats/include/f99/formats/crd.hpp` (structural). Files: `DATA/AUDIO/CRWD/CROWD.CRD`
(4456 bytes) and `TRAFF.CRD` (1384 bytes), each paired with the same-named `.BNK`.
**Coverage: 2 of 2 parse.** Only two samples exist, so most field meanings are hypotheses.

## Layout (little-endian)

| Offset | Type | Field | Confidence |
|---|---|---|---|
| 0x00 | char[4] | `CRDl` | confirmed |
| 0x04 | u8 | version = 2 | confirmed (both) |
| 0x05 | u8[2] | 0 | |
| 0x07 | u8 | unknown (CROWD 0x46, TRAFF 0x04) | unknown |
| 0x08 | 2 × {u16 a, u16 b, u32 c, u32 d} | parameter groups: CROWD (30,15,500,200) (150,40,300,100); TRAFF (2,1,200,100) (4,1,200,100) | layout confirmed, meaning unknown |
| 0x20 | u8[8] | bank slots used, `0xFF` = unused: CROWD 0,1,2,3; TRAFF 0 | strong: equals the sound count of the paired bank (4 and 1) |
| 0x28 | 16 × 16 bytes | records `01 FF 00 00` + 6 × u16 (e.g. 350, 450, 0x8000, 3, 0, 4); all 16 present in CROWD, all zero in TRAFF | layout confirmed |
| 0x128 | u32[16] | references relative to 0x128 into the table area (two groups of 8; 0 = none). CROWD: 0x40, 0x43C, 0x838, 0xC34 / 0x220, 0x61C, 0xA18, 0xE14 — they do not point at table starts | layout confirmed, purpose unknown (possibly saved cursors) |
| 0x168..EOF | u8[512] × n | byte tables, each non-decreasing (CROWD 8 tables, e.g. 49→127, 28→108; TRAFF 2 constant tables 117 and 67) | layout confirmed (area is exactly 8×512 / 2×512); strong hypothesis: response curves (crowd level → volume/pitch) |

## Open questions
- Meaning of the parameter groups and record fields; how the curves are indexed. Needs the
  executable's crowd-mixer code (not yet located).
