# Commentary indexes (DATA/AUDIO/SPEECH) and AIAUD tables

Parser: `formats/include/f99/formats/speech.hpp`. All `.STR` files are concatenated MicroTalk SCHl
streams (SCHL.md); the indexes below give each stream's offset. **Coverage: every stream of the four
`.STR` files is referenced exactly once by its index (12,076 streams).**

## SPEECH.INF → SPEECH.STR (event phrases) — confirmed

| Offset | Type | Field |
|---|---|---|
| 0x00 | char[16] | version `V1-15-23`, NUL padded |
| 0x10 | u32 | 0; read by the exe (0x435d20) and used to pick the `AUDSPC.W?` suffix letter |
| 0x14 | u16 | group count G = 1101 |
| 0x16 | u16 | stream count S = 4676 |
| 0x18 | u32[S] | SCHl offset of each stream in SPEECH.STR (equal to a linear scan of the file) |
| +4S | u16[G] | first stream of each group; group g = streams [start[g], start[g+1]) |
| +2G | u8[S] | per-stream flags: 0x80 (4118), 0x85 (504), 0x81 (54) |

Size = 0x18 + 5S + 2G exactly. From the executable (rip FIFA99.EXE v1.1, traced by the ExeRE
agent): loader 0x433e34; play routine 0x434980 takes `(group, variant)` and plays stream
`start[group] + variant`, dispatching on `flags & 0x7F` through a 10-entry handler table at 0x433e0c;
the AI-audio callback 0x43493c receives **group = commentary event id** and a variant, and falls back
to group 1075 variant 0 when the speech queue refuses. So the phrase id scheme is
`(event group 0..1100, variant 0..n-1)`; 278 groups are empty (unused events). Groups 526–717 use
handler 5 and groups 741–759 handler 1; the handlers' semantics are not traced yet.

Extracted as `SPEECH/gGGGG_vV.wav` by `f99-audio-extract`.

## PLAYERS.OFF / TEAMS.OFF / STITCHED.OFF — confirmed layout, strong id semantics

Per-id layout (PLAYERS, TEAMS):

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | id count N (PLAYERS 2850, TEAMS 233) |
| 4 | u32 | clips per id C (PLAYERS 2, TEAMS 5) |
| 8 | u32[N] | ids, strictly ascending |
| 8+4N | u32[N*C] | SCHl offsets in the .STR, id-major |
| end-4 | u32 | size of the .STR |

Pair layout (STITCHED): u32 count (535), then `{u32 id, u32 offset}[count]`.

**Ids are FCDB database ids** (strong): 2736 of 2850 PLAYERS ids and 501 of 535 STITCHED ids are
player ids of `DATA/CMN/FE/FCDB.DBI` (e.g. 36 → Nilo, 9130 → Zahovic); 232 of 233 TEAMS ids are
FCDB team ids (6 → Flamengo, 98 → FC Barcelona). Random ids would match ~40%. The unmatched ids are
presumably players/teams dropped from the shipped database. What distinguishes the two PLAYERS clips
(intonation variants?) and the five TEAMS clips, and when STITCHED names are used, is not yet known.

## CMN/AIAUD tables (AUDSFX.W, AUDSPC.W{B,E,F,G,I,J,S}) — partial

Records of 3 bytes followed by `00 "cRC" u32` (the same trailer as CHANT.EAM). `AUDSPC.WE/WF/WG/WI/WJ/WS`
are byte-identical (560 records, nearly all `00 00 64`); `AUDSPC.WB` holds 1110 records with
varied first bytes (`0E 01 64`, `00 01 64`, `03 00 64` …); third byte 0x64 = 100 in most records.
The exe builds the name as `"audspc.%s%c"` (0x46a3ac) with the suffix letter from a table at
0x46a223 indexed by SPEECH.INF+0x10, and `"audsfx.%c"` with `w`. How a record maps to an event
group was not traced; the record count (1110) is close to but not equal to the 1101 groups, so no
mapping is asserted here.

## Open questions
- Semantics of play handlers 1 and 5 and of the per-id clip variants.
- AUDSPC record fields and the AI event → (group, variant) selection logic.
