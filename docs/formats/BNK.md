# BNKl sound banks (.BNK)

Parser: `formats/include/f99/formats/bnk.hpp`. **Coverage: 305 of 305 banks, 751 of 751 sounds decode.**

| Files | Version | Content |
|---|---|---|
| `DATA/AUDIO/CHANTS/C000xxyy.BNK` (298) | 4 | crowd chants; 2 slots sharing one sample, panned 0 / 127 (PT `0x0C`) |
| `DATA/AUDIO/SFXS/GAME0?.BNK`, `PLRS0?.BNK` | 2 | game SFX; player voices (PCM, 8 kHz) |
| `DATA/AUDIO/CRWD/{CROWD,CMIDI,TRAFF}.BNK` | 2 | crowd loops, crowd instrument samples driven by MIDx, traffic |

## Header (little-endian) — confirmed

| Offset | Type | Field |
|---|---|---|
| 0x00 | char[4] | `BNKl` |
| 0x04 | u8 | version (2 or 4) |
| 0x05 | u8 | 0 |
| 0x06 | u16 | slot count |
| 0x08 | u32 | end of headers = offset of first sample data |
| v4: 0x0C | u32 | end of sample data (chants; e.g. 0x4E84 = 0x80 + 1340 frames × 15) |
| v4: 0x10 | u32 | 0 |
| v2: 0x0C, v4: 0x14 | u32[slots] | offset of each sound's PT header **relative to its own table entry**; 0 = empty slot |

`CMIDI.BNK` has 34 slots, filled only at 20, 22, 24, 26, 28, 30, 32, 33 — exactly the program numbers
used by the crowd MIDx sequences (confirmed: MIDx program change = bank slot, see MIDX.md).

## Per-sound PT header — confirmed (format in SCHL.md)

| Tag | Use in banks |
|---|---|
| `0x83` | absent/0 = PCM16LE, 7 = EA-XA v1 (mono 15-byte or stereo 30-byte frames) |
| `0x84` | rate; default 22050; 8000/11025/13000/14000/16000 occur |
| `0x85` | samples per channel |
| `0x86`/`0x87` | loop start / end sample (621 sounds) |
| `0x88` | absolute data offset in the bank (several slots may share data) |
| `0x06` priority, `0x07`, `0x08`, `0x0A`, `0x0C` pan (0..127), `0x0E` volume?, `0x0F`, `0x10`, `0x11`, `0x13`, `0x91` (=100), `0x92` (=2), `0x93` (=0) | playback parameters; semantics unverified beyond pan |

Sample data has no per-block history: EA-XA decoding starts from zero history and runs
`ceil(samples/28)` frames. Evidence: for every sound the span to the next data offset equals
`frames*15*channels` (EA-XA) or `samples*2*channels` (PCM) up to alignment padding; PCM is
little-endian (big-endian reading doubles the RMS and produces noise).

## Open questions
- Semantics of tags 0x07/0x08/0x0E/0x0F/0x11/0x13/0x91–0x93 (envelope/volume/random ranges per
  vgmstream naming, not verified against the executable).
