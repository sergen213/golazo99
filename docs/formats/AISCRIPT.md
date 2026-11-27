# AISCRIPT.VIV — cut-scene scripts

`DATA/CMN/AI/AISCRIPT.VIV` (a BIG/VIV archive, docs/formats/BIG.md) holds `sctable.sti` and 139 `*.sci`
scripts. Loaded by `Script_loadAll` 0x40A240, registered by `Script_register` 0x4625E0, run by the engine
0x462000–0x4655C4 (port: `simulation/src/aiscript.cpp`, behaviour in docs/REPLAY_CUTSCENES.md). All values
little-endian; coordinates are pitch units relative to the scene anchor 0x6633CC, mirrored per axis by
0x6633D2 / 0x6633D4 (±1).

## sctable.sti (`Script_copyTable` 0x462114)

u32 count, then count × 0x30-byte records:

| off | type | meaning |
|---|---|---|
| +0x00 | char[16] | `.sci` member name |
| +0x10 | u32 | category id (category = ((id & 0xFF0) >> 4) − 1; low nibble ≠ 0: fixed single slot) |
| +0x14 | u32 | situation mask (matched by 0x4621F0) |
| +0x18 | u32 | context mask (match context bits 0x663410, 0x4646FC) |
| +0x1C | u32 | match filter |
| +0x20 | char[16] | VIV name |

Category slots: 0xBC bytes at 0x663B88 (+4 count ≤ 0x2D, +8 script pointers).

## .sci header (0x38 bytes)

| off | type | meaning |
|---|---|---|
| +0x00 | i32 | script id (used when registered with id −1) |
| +0x04 | u32 | flags (0x40 / 0x80 win / lose filter in `Script_pickForCategory` 0x4628FC) |
| +0x0C | u16 | version, must be 0x44 |
| +0x0E | u16 | total frames (0x6633F4) |
| +0x10 | i16 | sound events (the first entries of the event pool) |
| +0x12 | i16 | events in the pool |
| +0x14 | i16 | actor tracks |
| +0x16 | i16 | camera tracks (one is picked at random by `Script_start` 0x464CD4) |
| +0x18 | i16 | groups (1 or 2 teams) |
| +0x1A | i16 | runtime rows |
| +0x1C..+0x34 | ptr ×7 | section pointers, filled at registration |

Sections follow the header in this order (0x4625E0):

| ptr | size | content |
|---|---|---|
| +0x1C → +0x38 | 0x14 × [+0x1A] | runtime rows, zeroed |
| +0x20 | 0x10 × [+0x12] | event pool |
| +0x24 | 0xC × [+0x16] | camera tracks |
| +0x28 | 0xC × [+0x14] | actor tracks |
| +0x2C | 8 × [+0x18] | groups (+1 byte: first actor track of group 1; +4 / +0xC track pointers) |
| +0x30 | 0xC | referee track |
| +0x34 | 0xC | ball track |

A track is i16 event count, +4 first event, +8 cursor (both patched to point into the pool). Events are
assigned to tracks consecutively: sound events, camera tracks, actor tracks, referee, ball.

## Events (0x10 bytes)

+0x08 u16 frame (the event runs when the script clock 0x6633F0 equals it), +0x0C u16 opcode; operand
layout per executor:

* Sound 0x463004: opcode 0x13, +0 u32 sound id 1..0x1E (crowd / SFX / commentary callbacks).
* Camera 0x46312C: raw 16 bytes copied to the ScriptCam block; opcodes 0x19 / 0x1B track a scripted player
  (+0 i16 group + 1 or 0 = referee, +2 i16 shirt-order index). Update 0x4E821C (camera mode 25).
* Actor 0x4637B0: 1 play anim (+0 u16 degrees, +2 u16 anim index + registered base 0x1C4 + slot·0x80,
  +4 u8 blend ×2, +5 u8 start); 2 turn rate (+0 i32 degrees); 3 anim rate; 4 / 5 move, 6 warp (+0 i16 x,
  +2 i16 y, +4 i16 z, +0xA i16 0 = snap); 0x16 height; 0x17 take ball; 0x18 release ball; 0x1D flag.
* Ball 0x463D10 (op = i16 at +0xC): 4 place, 0x1F timed kick, 0x20 ground pass (+0/+2/+4 position, +0xA
  i16 kick time, ×4 frames).

Clip names referenced by actor tracks resolve through the AISEQS name table (0x45F53C) and are registered as
script anims by 0x4CC810.
