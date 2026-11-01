# SCHl audio streams (.ASF, .STR, audio inside .MAD)

Parser/decoder: `formats/include/f99/formats/schl.hpp`, `utk.hpp` (MicroTalk).
Tests: `tests/test_audio_synthetic.cpp`, `tests/test_audio_original.cpp`.

## Files

| Files | Streams | Codec | Rate / ch |
|---|---|---|---|
| `DATA/AUDIO/MUSC/*.ASF` (6) | 1 each | PCM16LE | 22050 / 2 |
| `DATA/AUDIO/SPEECH/{SPEECH,PLAYERS,TEAMS,STITCHED}.STR` | 4676 / 5700 / 1165 / 535 | MicroTalk 10:1 | 22050 / 1 (one stream 22000) |
| `DATA/VIDEO/*.MAD` (21 of 22) | 1 each, interleaved with video | EA-XA v1 | 22050 / 2 (EALOGO 48000) |

The crowd `.BIG` files contain MIDx sequences, not SCHl (see MIDX.md). No standalone video `.ASF`
exists on the CD. **Coverage: 12,103 of 12,103 streams decode, each to exactly the header sample count.**

## Chunk layout (little-endian sizes) — confirmed

A stream is a chunk sequence; `.STR` files are plain concatenations of streams (no padding).

| Chunk | Layout |
|---|---|
| `SCHl` | id, u32 size (incl. 8-byte header), PT patch header |
| `SCCl` | id, u32 size = 12, u32 number of `SCDl` blocks (always matches) |
| `SCDl` | id, u32 size, u32 samples in block (per channel), codec payload |
| `SCEl` | id, u32 size = 8 |

In `.MAD`, `MADk/MADm/MADe` video chunks are interleaved between `SCDl` blocks and may follow `SCEl`.

## PT patch header — confirmed for the tags below

`"PT"`, u16le platform (0 = PC), then tag records: `tag u8, len u8, value (len bytes, big-endian)`.
Tags `0xFC/0xFD/0xFE` carry no value; `0xFF` ends the header (then zero padding to 4 bytes).

| Tag | Meaning | Evidence |
|---|---|---|
| `0x00` | unknown, always 2 in SCHl | all 12,103 streams |
| `0x06` | priority (101 in streams, 30–100 in banks) | |
| `0x1B` | unknown, 30 in MAD audio | 21 streams |
| `0x82` | channels (default 1) | |
| `0x83` | codec: absent/0 = PCM16LE, 7 = EA-XA v1, 9 = MicroTalk 10:1 | block sizes match each codec exactly |
| `0x84` | sample rate (default 22050) | |
| `0x85` | samples per channel | equals sum of `SCDl` counts in every stream |
| `0x86`/`0x87` | loop start / loop end (inclusive) | banks |
| `0x88` | BNK: absolute offset of sample data | banks |
| `0x8A` | always 0 | |
| `0x07..0x13`, `0x91..0x93` | bank-only playback parameters (see BNK.md) | |

## Codecs

### PCM16LE (no 0x83 tag) — confirmed
`SCDl` payload = `count * channels` interleaved s16le samples (payload size equals `count*ch*2`
in every music block; first samples of FATBOY.ASF are small values around 0).

### EA-XA v1 (0x83 = 7) — confirmed
Per block: per-channel `{s16 current, s16 previous}` history, then 28-sample frames, then a 2-byte
terminator. Stereo frame (30 bytes): byte 0 = coefficient indices (L high nibble, R low), byte 1 =
shift nibbles (L high, R low), 28 bytes each holding an L (high) and R (low) nibble. Mono frame
(15 bytes, used in banks): one `coef<<4 | shift` byte + 14 bytes, high nibble first.
`sample = (nibble << (20 - shift) + c1*cur + c2*prev + 0x80) >> 8`, clamped, with
`(c1, c2) ∈ {(0,0), (240,0), (460,-208), (392,-220)}`.
Evidence: EALOGO.MAD audio decodes bit-identically to FFmpeg 8 `adpcm_ea` (first 266,896 samples;
FFmpeg drops the last 20); mono nibble order verified on 45 bank sounds (high-first wins 36:9 on
high-frequency energy, 2 vs 516 clipped samples).

### MicroTalk 10:1 (0x83 = 9) — confirmed
EA's 12th-order LPC / CELP speech codec, 432-sample frames (4 × 108 subframes), LSB-first bit reader.
Bitstream semantics follow the public reverse engineering (utkdecode, vgmstream `utkdec.c`); the
reflection-coefficient table was taken from vgmstream after an independently reconstructed table
produced an implausible spectrum (+20 dB at 2–4 kHz). FIFA 99 framing, established from the data:

| Offset | Field |
|---|---|
| payload+0 | u8 flag: 1 = stream header follows (first block of each stream), 0 = continue |
| payload+1 | bitstream: [header: 1 bit reduced bandwidth, 4 bits multipulse threshold, 4 bits base gain, 6 bits gain multiplier] then frames |

Decoder state (LPC history, adaptive codebook, header) persists across blocks of one stream; each
block restarts the bit reader on a byte boundary. A stream's last block may end mid-frame (decode
the frame, keep `count` samples). Evidence: decoding every MicroTalk block (291,036 in SPEECH.STR alone) consumes the
payload to within 8..39 bits (uniform: 4-byte block padding plus one byte), which a wrong codebook
or framing cannot do; the long-term spectrum falls off with frequency and spectrograms show pitch
harmonics/formants. 0.037% of decoded commentary samples clip (the recordings are mastered hot).

## Open questions
- Meaning of PT tags `0x00` (=2), `0x1B` (=30), `0x8A` (=0) in streams.
- Whether the game attenuates commentary on playback (peaks reach full scale).
