# GEN4TBLS — formation tables (`DATA/CMN/AI/GEN4TBLS.T`)

Parser: `formats/src/gen4tbls.cpp` (`f99::formats::Gen4Tables`). Match loader:
`f99::sim::loadFormationTables` (`simulation/src/data_formations.cpp`) into `MatchData::formations`.
Test: `tests/test_gen4tbls.cpp`.

The file is a [BIG](BIG.md) archive (41144 bytes: `BIGF`, declared size 0xA0B0 = 41136, 7 entries,
header size 140, then the usual 8-byte `\0cRC` trailer). Member payloads are **little-endian** and
used in place by the exe. Evidence: FIFA99.EXE v1.1 consumers below and byte samples from the CD file.

```
00000000: 4249 4746 0000 a0b0 0000 0007 0000 008c  BIGF............
00000010: 0000 008c 0000 0005 4739 3948 4400 0000  ........G99HD...
00000020: 0094 0000 0044 4739 394b 4f2e 464d 5400  .....DG99KO.FMT.
```

## Members

| Name | Offset | Size | Content |
|---|---|---|---|
| `G99HD` | 140 | 5 | `400\r\n` |
| `G99KO.FMT` | 148 | 68 | kick-off positions |
| `G99PL.FMT` | 216 | 20332 | open-play positions per zone |
| `G99PK.FMT` | 20548 | 136 | penalty positions |
| `G99FK.FMT` | 20684 | 20332 | free-kick positions per zone |
| `G99AT.FMT` | 41016 | 100 | attack participation by mentality × role class |
| `G99DF.FMT` | 41116 | 20 | defensive lerp weight by mentality |

## Loading

`Formation_loadTables` 0x4CE374 loads `G99HD`, then for the names `{KO, PL, PK, FK}` (name table
0x58B130) member `G99%s.FMT`, falling back to `G99%s.FMM` when the `.FMT` member does not exist (BIGF
exists-check 0x461C40, load 0x461F90), into pointers 0x6764CC..0x6764D8; then `{AT, DF}` (0x58B140)
the same way into 0x6764C4 / 0x6764C8. The CD file has only `.FMT` members; the parser implements the
same fallback. Lookup is case-insensitive.

`FUN_004CE4CC` binds per formation slot `s` (0..16) through `Formation_bindSlot` 0x4CE9D0:
`KO+s*4`, `PL+s*0x4AC`, `FK+s*0x4AC`, `PK+s*8` into 0x6763B4+s*16.

**G99HD**: meaning unknown. Its 5 bytes `400\r\n` are loaded but not read by the match code beyond
loading.

## Slots and zones

17 slots: 0 GK, 1 sweeper, 2–6 defensive line, 7–11 midfield, 12–16 forwards. Role class per slot
(table 0x58B028): `{0,1,2,2,2,2,2,3,3,3,3,3,4,4,4,4,4}`.

PL/FK are indexed by ball zone `zone = col + 13*row`, col 0..12, row 0..22 (299 zones); 1196 = 299 × 4
bytes per slot.

## KO — kick-off (17 × 4 bytes)

int8 `{x0, z0, x1, z1}`: two kick-off variants. Consumer 0x4CFA18 picks variant 0 when the team is
`DAT_0065f24c`, else variant 1.

```
00000094: 00b4 00b2 01cb ffc9 1cd6 20d2 09d6 09d0
```

Slot 0 (GK) = `(0,-76 | 0,-78)`; slot 14 (centre forward) = `(0,-12 | 0,-12)` (`00f4 00f4` at 204).

## PL — open play (17 × 299 × 4 bytes)

int8 `{attackX, attackZ, defendX, defendZ}` per zone. Consumer `Formation_slotPosition` 0x4CF678.

Slot 12, col 6 (`zone = 6 + 13*row`):

| Row | Bytes | attack (x,z) | defend (x,z) |
|---|---|---|---|
| 1 | `22f2 1cf5` (file offset 0x3934) | 34, -14 | 28, -11 |
| 11 | | 36, 43 | 34, -7 |
| 21 | | 23, 72 | 40, 55 |

Slot 0 (GK) at col 6 is `(0,-84 | 0,-83)` in rows 1, 11 and 21 (not constant across columns: zone 0
is `feae feab` = `(-2,-82 | -2,-85)`). These match the GameplayAI notes.

## FK — free kick (17 × 299 × 2 × 2 bytes)

int8 `{x, z}` per zone and variant; consumer 0x4CFD00 reads `variant = zone*2 + (team != kicking team)`.
Slot 12, col 6, row 1: `20fc 1d29` → kicking `(32,-4)`, defending `(29,41)`.

## PK — penalty (17 × 8 bytes)

int16 `{x0, z0, x1, z1}` in absolute units; consumer 0x4CFC04 scales them by 0x58B110 / 0x58B114.

```
00005044: 0800 2bf5 0000 07f8 9901 80f8 5100 76ff
```

Slot 0 = `(8,-2773 | 0,-2041)`.

## AT — attack participation (25 × int32)

`[mentality 0..4][roleClass 0..4]`; consumer `Formation_attackParticipation` 0x4CF450 reads
`AT + 0x10 - 2*attr[+0x2E]`, clamped to 0..0x80.

```
mentality 0: 0,  80,   0,  0,   0
mentality 1: 0,  87,  30, 16,  19
mentality 2: 0,  94,  55, 26,  48
mentality 3: 0, 101,  88, 52,  77
mentality 4: 0, 108, 119, 92, 119
```

## DF — defensive lerp (5 × int32)

`{74, 56, 35, 16, 0}` (`4a00 0000 3800 0000 2300 0000 1000 0000 0000 0000`); consumer
`Formation_lerpByMentality` 0x4CF5F8 lerps by `DF[mentality]/128` when not in possession.
