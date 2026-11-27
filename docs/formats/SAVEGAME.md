# Saved games: original `user\game%04.4d.sav` and the native format

## Original (FIFA99.EXE; no sample files available — layout from code only)

Writer 0x43A3D8 (header 0x43A524), loader 0x43A744, slot names 0x43A09C/0x43A168/0x43A2D0, 100 slots.

| Part | Content |
|---|---|
| header 0xA0 | +0x00 name (32), +0x21 name (32), +0x42 competition-type name (FCLG table 0x43A604, id − 4), +0x64 type, +0x70 text, +0x88 `afiF` (0x46696661), +0x8C `cp99`, +0x90 checksum (0x4994D0) of the blobs, +0x94 checksum of header bytes 0..0x87, +0x98 packed state size, +0x9C database blob size (the loader 0x43A744 finds the database blob at +0xA0 + [+0x98]) |
| RefPack(state blob) | 0x25EE0 bytes = static block 0x633060 (copied by 0x4A9FF0 / 0x4A9FD0): 0xB8-byte competition setup (type, team ids, 6-lane RNG seed), match days played, 2-bit packed array (+0x10EC), options copy (+0x12F4, 0x39 bytes), one "played" byte per match record (+0x135C …) |
| RefPack(database blob) | 0x439B88 with flags 0xF: same container as user\*.db — header {"FCDB", 0x10000, total size, 0x20, 4 section sizes}, sections `u32 count | tableId<<24` + raw records (xfer 4 B, tmmng 0x70 B, custom 0x2C B, cusplyr 0x20 B) |

Checksums (0x4994D0): CRC-16/ARC table (poly 0xA001 reflected, table 0x586888) with initial value 0xFBEA;
+0x90 covers [+0x98] + [+0x9C] bytes after the header (packed state + database blob), +0x94 header bytes 0..0x87. Header
strings: +0x00/+0x21 strncpy(0x20) of the current match's team names, +0x42 FCLG type name (types 4..15:
0x328,0x19B,0x421,0x3DC,0x4CE,0x2F5,0x702,0x84A,0x8CF,0x914,0x9A9,0x189; 16 0x30B; 17 0x1B6; 18 0x1D7;
19 0x301; 20/21 setup name +0xA4), +0x64 type, +0x68/+0x6C structure kind, +0x70 "%s" of the setup name.
Database blob 0x439B88: RefPack of {"FCDB", 0x10000, total, 0x20, sizes[4]} + sections xfer(5), tmmng(6),
custom(3), cusplyr(4).

Loading rebuilds the competition from the setup and replays it (0x4A9E10 with param 1, 0x4AA248). The
competition engine is now exact (GAME_MODES.md), and `Competition::save` / `Competition::load` produce /
consume exactly the 0x25EE0-byte state blob.

Import/export: `gameplay::exportOriginalSave` / `importOriginalSave` (gameplay/src/save.cpp) write / read the
whole file as above with `formats::refpack::compress` (greedy hash-chain LZ77 emitting the four RefPack
opcodes; not byte-identical to the exe's compressor 0x4A83B0, whose match search is untraced). All four user
tables are carried (`gameplay::userDbBlob` / `applyUserDbBlob`; loader check 0x439D4E: magic and +4 = 0x10000;
the bit-transposed section variant, bit 30, is never written and is rejected). Record layouts: xfer u32
(player 0..13, original team 14..22, current team 23..31); tmmng 28 dwords (gameplay/tactics.hpp, packer
0x523460, unpack 0x52168C); custom 11 and cusplyr 8 dwords stored raw. Import maps the type to the FE mode (16 → 3, 0x14 → 8, 0x15 → 9,
0x11..0x13 → 10, else 11). Verification: `tests/test_frontend_teamsave.cpp` (round trip, checksum rejection)
and `reverse/gameplay/oracle/osave.py` (runs the exe's CRC 0x4994D0 and RefPack decoder 0x479360 under
unicorn on the exported file: both checksums match, the decoded state equals the native block). The full loader
0x43A744 (file I/O, 0x439D18 table merge) is not emulated; no original season saves exist to test against.

## User tables `user\*.db`

`gameplay::saveUserTables(game, mask)` / `loadUserTables(game)` (0x439DEC / 0x439EA4): one file per table in
`<dataDir>/user/` — xfer.db (mask 1), tmmng.db (2), custom.db (4), cusplyr.db (8) — each RefPack of the same FCDB
container holding that one table. A missing or malformed file leaves the table empty (0x4A6868). The front end
loads them at start-up; TMMENU IC05 writes mask 3 (0x43B578). Loading re-derives the per-save rosters from the
0x4ABD90 squad rule (FCDB roster minus transferred-out, plus transferred-in, capped at 25).

## Native (`gameplay/src/save.cpp`)

`$XDG_DATA_HOME/fifa99-native/saves/game%04d.f99s` (fallback `~/.local/share/fifa99-native`), slots 0..99.

```
"F99NSAVE" u32 version (2; version 1 files load with TMGT = packed u32 xfer records and empty other tables)
chunks: char tag[4], u32 size, bytes
  NAME  slot name (UTF-8)
  NEXT  optional: current match "home\0away" team names (original header +0 / +0x21; LOADGAME column)
  OPTS  57-byte options block
  MODE  game mode byte
  SELC  per side {league, team, kit} i32, stadium, time of day, weather, golden-goal target, training drill
  COMP  the exe's 0x25EE0-byte persistent block (Competition::save; empty when no competition); loading replays it
  TMGT  the four user tables as one 0x439B88 FCDB container (mask 0xF)
  TEAM  teams differing from the original database {index, budget, roster}
  PLYR  players differing from the original database {index, full record}
```
All integers little endian. Unknown chunks are ignored; missing required chunks or a newer version fail without
touching the game state. `options.sav` is persisted byte-identically to the original format (see OPTIONS_SAV.md).
