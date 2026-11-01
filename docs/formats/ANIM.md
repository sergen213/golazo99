# Player animation clips (magic `01 0B`) — MOAI.VIV and ANIM.BIG

Decoder: `formats/include/f99/formats/anim.hpp` (`AnimClip`, `PlayerRig`). Tools: `f99-anim-inspect`
(list / describe / json / skeleton), `f99-model-export --anim` (glTF animations on the player skin).
Tests: `tests/test_anim.cpp`. Confidence: **C** confirmed, **S** strong hypothesis, **U** unverified.

## Containers

| File | Entries | Notes |
|---|---|---|
| `DATA/CMN/AI/MOAI.VIV` (BIGF) | 637 clips, 27,803 keys | in-game motion library ("motion AI"); names like `ALWLKF2`, `LLRUNA3`, `FSTNDA1` |
| `DATA/BE/ANIM.BIG` (BIGF) | 3 clips: `fronte` (447 keys), `ulsjga5`, `aaaaaa` | front-end/menu clips |

Clip names are not stored in the executable; they are referenced indirectly (probably via
`AISEQS.TBI`, U). Names follow `<class letter><4-letter action><variant letter><digit>`; actions are
readable for locomotion — `LWLK` walk, `LJOG` jog, `LRUN` run, `LSPR` sprint, `STND` stand — and
the clips render as such (`LLRUNA3` run cycle, `FSTNDA1` idle stand, `ARCRYA3` arms-up celebration).
The class letter and the rest are U.

## Header (all u16 LE unless noted)

| Off | Field | Values | Conf |
|---|---|---|---|
| 0 | magic | `01 0B` (0x0B01) | C |
| 2 | headerSize | 116 (623 MOAI clips + ANIM.BIG), 36 (13 raw MOAI clips), 160 (`AAAAAA`) — offset of the first key block | C |
| 4 | ticks | = 4·keys in MOAI (+2 on 127 clips, −12 once); = 2·keys in ANIM.BIG | C |
| 6 | keyCount | equals the number of decoded key blocks in every clip | C |
| 8 | i16[3] marks | −1 or tick positions, e.g. `0, ticks, 0` (loop/event markers?) | U |
| 14 | flags | bit 15 set ⇒ every key stored raw (the 13 clips with headerSize 36) | C; other bits U |
| 16 | channelCount | 9 + 3·tripletCount + 4·quatCount (80 or 121) | C |
| 18 | (unknown) | always 5 | U |
| 20 | tripletCount | 5 (16 in `AAAAAA`) | C |
| 22 | quatCount | 14 (16 in `AAAAAA`) | C |
| 24 | u8[12] | constant `00 00 01 F0 91 24 00 00 BF FD 00 00` (ANIM.BIG `…01 0F…`) | U |
| 36 | u8[channelCount] | bit width per channel (only when bit 15 of flags is clear) | C |

## Key blocks

Each key: `u16 blockSize` (includes itself, padded to a multiple of 4 with `FE`), then:

- **Full key** (the first key of a compressed clip; every key of a raw clip): `channelCount × i16`
  (channel 0 read unsigned).
- **Delta key** (all later keys of a compressed clip): channels 0–8 as raw 16-bit, then channels
  9…n−1 as a bitstream: **MSB-first inside little-endian 16-bit words**, each channel `width` bits,
  two's-complement, **added to the previous key**. Width 0 = unchanged.

C: the brute force over bit order (LSB/MSB, 8/16/32-bit units), sign coding and reference
(previous vs first key) leaves exactly one combination under which all 27,803 keys keep their 14
quaternions at length 256 ± 1 (others drift by 10–300). In MOAI clips channel 0 of delta keys has
bit 15 set; ANIM.BIG doesn't — the decoder masks it and uses position (first key full) instead.

## Channels (80-channel player layout)

| Ch | Meaning | Conf |
|---|---|---|
| 0 | flags: bit 1 right foot planted, bit 2 left foot planted (`6` standing, `0` flight phase of runs); bits 3/6 U | S (940/1300 bit-1-only keys have the right foot lowest, 887/1234 bit-2-only the left) |
| 1 | facing yaw, 1024 = 360° (wraps 1023→0); already contained in the quaternions | C (ARCRYA3: −904 units ⇔ −318° body turn) |
| 2 | small signed value (±50), U | U |
| 3, 5 | root ground travel x, z (×4); `LLRUNA3` advances ≈525 per 2 keys along +z | S |
| 4 | pelvis height (×4) — always equal to channel 10 | C |
| 6, 7, 8 | constant per clip (e.g. 239, −981, 1118); U (contact/ball parameters?) | U |
| 9–11 | triplet 0: pelvis (TorsoChn) position (×4) | C |
| 12–14 | triplet 1: left shoulder offset in UpperTorso frame (×4) | C |
| 15–17 | triplet 2: right shoulder offset (×4) | C |
| 18–20 | triplet 3: left hip offset in LowerTorso frame (×4) | C |
| 21–23 | triplet 4: right hip offset (×4) | C |
| 24–79 | 14 quaternions x,y,z,w (×256) for joints 1–14 in PCMD order (LowerTorso … LFoot) | C |

"×4": positions are stored at 4× model units. C: dividing by 4 puts every foot vertex of standing
and walking clips on the ground plane (min y between −15 and +1) and a standing hip at the height of
the leg chain; triplet ÷4 matches the joint offsets fitted from the skin within a few units.
The knee quaternions have channels x,y with width 0 (pure hinge about local z) — consistent with
the joint mapping.

## Player rig (driving PCMD `.xxx` skins)

| Joint | Parent | Local translation | Local rotation |
|---|---|---|---|
| 0 TorsoChn | — | triplet0/4 + (ch3, 0, ch5)/4 | identity |
| 1 LowerTorso | 0 | PCMD (0) | q0 |
| 2 UpperTorso | 1 | PCMD (60.62, 0, 0) | q1 |
| 3 Neck | 2 | (64.77, 0, 0) — fitted from skin, not in the file | q2 |
| 4 Head | 3 | PCMD (28.65) | q3 |
| 5 LUpperArm / 7 RUpperArm | 2 | triplet1/4, triplet2/4 | q4, q6 |
| 6 LLowArm / 8 RLowArm | 5 / 7 | PCMD (79.9) | q5, q7 |
| 9 RThigh / 12 LThigh | **1** (not TorsoChn as the PCMD links say) | triplet4/4, triplet3/4 | q8, q11 |
| 10/13 Low legs, 11/14 feet | chain | PCMD (115.4, 112.2) | q9/q12, q10/q13 |

Rotation of joint *j* = conjugate of the stored quaternion: `normalize(−x, −y, −z, w)`
(the stored value is the transpose of the parent-relative rotation). Bones point along local +X.
Y is up, the player faces +Z.

Evidence: in a standing clip the vertices shared by two joints coincide (in-chain pairs within
1–6 units) only with this hierarchy/convention; LowerTorso→thigh and UpperTorso→arm bind
transforms recovered by rigid fits of shared vertices (180° and 166° rotations, offsets ≈ triplets)
agree; Neck→Head fit reproduces the stored 28.65 length exactly and places the Neck at (64.769, 0, 0)
in the UpperTorso frame (test_anim). Rendered results: standing, running, walking/bending and
celebration poses (orthographic CPU previews and Blender renders of the exported glTF).

## Timing

ticks/keys = 4 (MOAI) or 2 (ANIM.BIG). The exporter assumes a 60 Hz tick (15 keys/s in-game):
`LLRUNA3` then advances 525/4/2 ≈ 66 units/key × 15 ≈ 985 units/s ≈ 2.3 standing heights/s
(≈ 4.2 m/s for a 1.8 m player), plausible for a run. U — no code evidence yet.

## Open questions

- Header bytes 24–35, field 18, marks, flag bits other than 15; channel 2 and 6–8.
- `AAAAAA` (121 channels, 16 triplets + 16 quaternions, static) belongs to an unknown rig.
- Where the executable decodes these clips (not located; the bit reader was not found by pattern
  search in the Watcom build).
