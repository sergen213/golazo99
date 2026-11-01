# FCDB — team/player database (`DATA/CMN/FE/*.DBI`) and FCLG UI strings (`FC*.BIN`)

Parser: `formats/src/fcdb.cpp` (`FcdbDatabase`, `FcdbNames`, `FclgStrings`). Tools: `f99-dbexplorer`
(joined JSON/CSV, validation), `f99-extract` (raw per-file JSON).

Evidence sources: cross-file consistency (counts and ids match between the binary table and every
language's name table), real 1998/99 squads (AC Milan: Maldini #3, Weah #14, Bierhoff #20, Albertini #4,
Leonardo #18, Boban #10), the manual (12 selectable leagues, 20-club European Dream League, 16–25 club
squads, 11 attribute names), and the EXE: loader `FUN_004a69d8`, magic/version check `FUN_004a69ac`,
player unpacker `FUN_005202b0`, team unpacker `FUN_004abd90`, league unpacker `FUN_0052e6b0`,
binary search `FUN_004a8a48` (decompiled in `/mnt/2nd4TB/FIFA99/generated/decomp/FIFA99.EXE.all.c`).

All integers little-endian. Bit ranges are `bits lo..hi` of the u32 word `wN` at byte offset 4·N.

## Files

| File | Magic | Content |
|---|---|---|
| `FCDB.DBI` | `FCDB` | leagues (53), teams (288), players (5741); patch: 53 / 294 / 5858 |
| `FCDB_<LANG>.DBI` (BRP DUT ENG FRE GER ITA JAP SPA SWE) | `STR0` | league names + team names in table order |
| `FCDBPENG.DBI` | `STR1` | 5741 player names in player-table order |
| `FCDBPJAP.DBI` | `STR1` | 5741 empty strings (Japanese build draws names differently) |
| `FC<LANG>.BIN` (8 languages) | `FCLG` | UI strings |

`FCDB_JAP.DBI` contains `none` placeholders instead of names.

## DBI container (`FCDB`, `STR0`, `STR1`)

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 4 | magic | confirmed |
| 4 | 4 | version = 501 (0x1F5; checked by the EXE for `FCDB`) | confirmed |
| 8 | 4 | absolute offset of table 0 (leagues / league names / player names) | confirmed |
| 12 | 4 | offset of table 1 (teams / team names; 0 or = table 0 in STR1) | confirmed |
| 16 | 4 | offset of table 2 (players; FCDB only) | confirmed |

Table: `u32 count`, `u32 recordSize`; if `recordSize == 0` an array of `count` u32 offsets relative
to the table start follows (the EXE converts them to pointers in place and sets the field to 1),
otherwise `count` fixed-size records follow. FCDB: leagues variable, teams 80 bytes, players 20
bytes, then 256 unidentified bytes before the file end.

## League record (variable)

| Field | Bits | Confidence |
|---|---|---|
| id | w0 0..11 | confirmed (game masks `& 0xFFF`) |
| unknown | w0 12..23 | always 0 on the CD |
| flag | w0 24 | always 0 |
| flag | w0 25 | 0 only for `INTERNATIONAL` — hypothesis: "club competition" |
| team count | w0 26..31 | confirmed |
| team ids | u16[count] after w0 | confirmed (all resolve to team ids) |

League 0–12 = the manual's 12 national leagues (+ `INTERNATIONAL` at 7), 13 = European Dream League
(20 teams), 14–51 = European-cup draw pools (`EC1QR1`, `EC2HH1`, …), 52 = `REST OF EUROPE`.

## Team record (80 bytes)

| Field | Bits | Confidence |
|---|---|---|
| id | w0 0..10 | confirmed (unique, `& 0x7FF` in the EXE) |
| budget (bankroll, thousands) | w0 11..27 | strong: 0 for national teams, AC Milan 100000 |
| club flag | w4 30 | confirmed: 246 clubs / 42 national teams; selects the player position field |
| nationality code (national teams) | w5 20..27 | confirmed: equals every squad member's nationality |
| squad size | w5 15..19 | confirmed |
| squad (player ids) | u16[≤26] at byte 28 | confirmed (6260 references, all resolve) |
| rival team id | w6 11..21 | strong (Milan↔Inter, Celtic↔Rangers, Everton→Liverpool, England→Rep. of Ireland) |
| kit/appearance bitfields | w1..w3 (5/5/6/5/5/4/2-bit groups), w4 0..9, 10..12, 13..20, 21..25, 26..27, 28..29, w5 0..14, w6 0..10 | extracted by `FUN_004abd90`, meaning **unknown** (exported in `raw`) |

## Player record (20 bytes)

| Field | Bits | Confidence |
|---|---|---|
| id | w0 0..13 | confirmed (strictly ascending, binary-searched) |
| nationality code | w0 14..24 | confirmed (England 10, France 25, Germany 16, Italy 13, Belgium 40 — matches national teams) |
| overall rating | w0 25..31 | strong (Schmeichel 98, Zidane 97, Maldini 96; sort key in `FUN_004a9098`) |
| value | w1 0..15 | strong: correlation 0.83 with overall; descending sort key |
| unknown | w1 16..17, 18..19, 20..23, 24..26, 27..30, 31 | extracted by the EXE, meaning unknown (appearance?) |
| attribute nibbles | w2, w3, w4 0..3 | see below |
| shirt number | w4 4..9 | confirmed (Beckham 7, Owen 10, Shearer 9, Zidane 21 at Juventus) |
| alternative position | w4 10..14 | strong (picked instead of the main field when the team's club flag is 0) |
| position (0 = goalkeeper) | w4 15..19 | confirmed for 0 (902 keepers), 0..16 observed |
| unknown | w4 20..27 (values 65..90), 28, 29, 30..31 | unknown |

### Attributes

`FUN_005202b0` unpacks 17 nibbles (0..15) into slots of the runtime player struct (+0x15..+0x25);
slot *i* comes from: 0 w2 0..3, 1 w2 8..11, 2 w2 12..15, 3 w2 16..19, 4 w2 20..23, 5 w2 24..27,
6 w2 28..31, 7 w3 0..3, 8 w3 4..7, 9 w3 12..15, 10 w3 20..23, 11 w3 24..27, 12 w3 28..31, 13 w4 0..3,
14 w2 4..7, 15 w3 8..11, 16 w3 16..19. Slot 14 is excluded from the skill-point sum (`FUN_0048a564`).

Names: the EXE holds a `{u32 slot, u32 long string id, u32 short string id}` table (rip `FIFA99.EXE`
file offset 0x184640) whose string ids index `FCENG.BIN`:

| Slot | Name | | Slot | Name |
|---|---|---|---|---|
| 12 | Speed | | 7 | Headers / Heading accuracy |
| 10 | Shot Power | | 4 | Ball Control |
| 11 | Shot Accuracy | | 1 | Agility |
| 0 | Acceleration | | 6 | Fitness |
| 13 | Tackle | | 5 | Creativity |
| 14 | Aggression | | | |

These are exactly the manual's 11 abbreviations (10 editable skills + aggression) — **confirmed**.
Slots 2, 3, 8, 9, 15, 16 are not in that table and are exported as `hidden<N>`. Two other EXE string
tables list Reaction, Pass Bias, Shot Bias, Awareness, Pass Accuracy and Attack Bias, which are the
likely names; slot 2 (strongest forward bias: mean 10.6 forwards vs 6.9 keepers) and slot 16 are
candidates for the shot/attack biases — **unverified**, not applied.

## STR0 / STR1 name tables

Table entries are offsets to cp1252 strings. Team-name entries have fixed fields:
`char abbreviation[6]`, `char shortName[11]`, then the NUL-terminated full name at +17 (the EXE
reads `+0x11` for the full name). Example: `Mtlgs` / `Metalurgs` / `Metalurgs`.

## FCLG UI strings (`FC<LANG>.BIN`)

`FCLG\0V1.7\0` followed by NUL-terminated cp1252 strings, zero-padded to a fixed 53927-byte buffer,
then the CD trailer. String id = index in the NUL-separated list **counting the magic as id 0**
(`2261 = "Speed"`, `229 = "Accel"` match the EXE's attribute table). All 8 languages hold 2628 ids.

## Validation (`f99-dbexplorer <FE dir> --validate`)

CD and patch: name/record counts equal, unique team ids, ascending player ids, all squad and league
references resolve, every club squad within 16..25 (manual), national-team players carry the team's
nationality code — all pass.

## Open questions

- Team kit bitfields, the remaining player fields (likely appearance: skin/hair/face/height), the 256
  bytes after the player table, slots 2/3/8/9/15/16 names, nationality code → country mapping.
