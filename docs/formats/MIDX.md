# MIDx event sequences (CHANT.EAM, crowd scripts)

Parser: `formats/include/f99/formats/midx.hpp`. **Coverage: 43 of 43 sequences parse** —
`DATA/AUDIO/CHANTS/CHANT.EAM`, 6 entries of `DATA/AUDIO/CRWD/COMO.BIG`, and 36 entries in the 16
BIGF archives nested inside `DATA/AUDIO/CRWD/CRWD.BIG` (entry names are empty strings).

## Layout — confirmed (grammar consumes every file exactly)

| Part | Bytes |
|---|---|
| magic | `MIDx` |
| events | `delta u8` then a MIDI channel event with **explicit status** (no running status): `8n/9n/An/Bn/En` + 2 data bytes, `Cn/Dn` + 1 data byte |
| marker | `delta u8, FF, type u8` (only `FF F8` occurs, 31×) |
| end | `delta u8, F0 2F 00` |
| trailer | zero padding; CHANT.EAM additionally ends with `"cRC"` + u32 (same trailer as the AIAUD tables) |

Absolute time = running sum of the 8-bit deltas. Events observed: note on/off, controller 7
(volume ramps) and 10 (pan), program change. `FF F8` occurs in runs between notes and appears to
be a delay filler that lets waits exceed 255 ticks (hypothesis; it carries no data).

## Semantics

- **Program change selects the bank slot** (confirmed): crowd sequences use programs 20, 22, 24,
  26, 28, 30, 32, 33 — exactly the filled slots of `CMIDI.BNK`; CHANT.EAM uses programs 0 and 1 on
  channels 0 and 1, matching the two hard-left/right panned slots of every chant bank.
- Notes cluster around 60 (53–67): strong hypothesis that note 60 plays the sample at its recorded
  pitch and other notes transpose it.
- Tick duration: 10 ms (SND sequencer 0x49BCF8 at 100 Hz); each delta is the wait after its event.
- Pitch: cents = PT tag 0x10 − (root tag 0x07, default 60 − key) · 100 (voice start 0x529733).
- Selection: crowd event e plays `rand % count` of CRWD.BIG group e (0x432F14); the crowd callbacks play
  `rand % 6` of COMO.BIG (0x432F88). See `docs/MATCH_AUDIO.md` "Crowd".
