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
handler 5 (phrase + home + away team name) and groups 741–759 handler 1 (team name + phrase); see
docs/MATCH_AUDIO.md.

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
(intonation variants?) is not known; the game selects the PLAYERS clip by phrase flag bit 7 or name call kind,
uses TEAMS clips {0,1,4} ({2,3,4} in cup finals) and plays STITCHED names for goal scorers (docs/MATCH_AUDIO.md).

## CMN/AIAUD tables (AUDSFX.W, AUDSPC.W{B,E,F,G,I,J,S}) — confirmed

Records of 3 bytes followed by `00 "cRC" u32` (the same trailer as CHANT.EAM). `AUDSPC.WB` holds
1110 records {cooldown class, queue mode, percent}, one per speech group; the other suffixes are
560-record placeholders. **The exe never loads AUDSPC.W\***: `AiAud_tableName` 0x46A3AC is only
called with AL=1 (`audsfx.w`, loaded over 0x58F688); the rule table is baked into the exe at
0x58E984 and equals `AUDSPC.WB` except groups 424/426. `AUDSFX.W` (484 bytes) holds crowd,
ambience and ball-sound parameters. Semantics and the selection logic: docs/MATCH_AUDIO.md.

Play handlers: 0 phrase, 1 team name + phrase (groups 741–759), 5 phrase + both team names
(groups 526–717); clip variants per id: PLAYERS clip = flags bit 7, TEAMS clips {0,1} or {2,3}
plus clip 4 (docs/MATCH_AUDIO.md).
