# CRDl crowd/ambience descriptors (.CRD)

Parser: `formats/include/f99/formats/crd.hpp`. Files: `DATA/AUDIO/CRWD/CROWD.CRD`
(4456 bytes) and `TRAFF.CRD` (1384 bytes), each paired with the same-named `.BNK`.
**Coverage: 2 of 2 parse.** Field meanings traced from the SND crowd mixer in FIFA99.EXE
(SNDcrowdstart 0x49CEBC, SNDcrowdevent 0x49D000, service 0x49D45C / 0x49D540 / 0x49D860); playback in
`audio/src/match/player.cpp` (see docs/MATCH_AUDIO.md, Crowd).

## Layout (little-endian)

| Offset | Type | Field | Confidence |
|---|---|---|---|
| 0x00 | char[4] | `CRDl` | confirmed |
| 0x04 | u8 | version = 2 | confirmed (both) |
| 0x05 | u8 | 0; set to 1 by the exe once the table references are relocated (0x49CE4B) | traced |
| 0x06 | u8 | SNDcrowdevent fired by SNDcrowdstart (0x49CF96); 0 in both | traced |
| 0x07 | u8 | controller weight % w (CROWD 0x46, TRAFF 0x04): mix c = (ambience · (512 − W) + controller · W) >> 9, W = w · 512 / 100 (0x49CDCF, 0x49D869) | traced |
| 0x08 | 2 × {u16 a, u16 b, u32 c, u32 d} | ambience groups: target a + random(b) (0..511), reached over c + random(d) SND ticks (0x49D540; random 0x52A840). CROWD (30,15,500,200) (150,40,300,100); TRAFF (2,1,200,100) (4,1,200,100) | traced |
| 0x20 | u8[8] | bank slots of the looping layers, `0xFF` = unused: CROWD 0,1,2,3; TRAFF 0 | traced (0x49CEBC) |
| 0x28 | 16 × 16 bytes | SNDcrowdevent records: u8 present (0 = error −8), s8 bank slot of a one-shot (−1 none), u16 0, u16 rise, u16 peak, u32 rate (16.16 per tick), u32 decay time (ticks = value · 33 >> 16). All 16 present in CROWD, all zero in TRAFF | traced |
| 0x128 | u32[16] | entry i points at 0x128 + 4i + value (relocated at 0x49CE0E); entries 0..7 = level curve of layer i, 8..15 = bend curve of layer i; indexed by c. CROWD: tables 0, 2, 4, 6 are levels, 1, 3, 5, 7 bends | traced |
| 0x168..EOF | u8[512] × n | curves (CROWD 8, TRAFF 2 constant tables 117 and 67) | traced |
