# EA MAD video (.MAD)

Container: `formats/include/f99/formats/mad.hpp` (native). Pixels: libavcodec `eamad` decoder, built
when FFmpeg is found (`F99_WITH_FFMPEG`, default ON; `formats/deps/audio.cmake`). Audio: native SCHl
EA-XA (SCHL.md). **Coverage: 22 of 22 files parse; all video frames decode (e.g. EALOGO 94/94,
INTROPC 2398/2398, CREDITS 403/403); 21 audio tracks decode to their header sample counts.**

## Chunks — confirmed

Same 8-byte chunk header as SCHl (`id`, u32le size incl. header). A file is a flat chunk sequence:

| Chunk | Content |
|---|---|
| `MADk` | intra (key) frame |
| `MADm`, `MADe` | inter frames (FFmpeg treats both as predicted frames) |
| `SCHl SCCl SCDl… SCEl` | one audio stream, blocks interleaved with the frames |

Frame chunk header (offsets from the chunk id; matches FFmpeg's eamad parser):

| Offset | Type | Field |
|---|---|---|
| 0x08 | u32 | 0 |
| 0x0C | u16 | 0x5555 (unknown) |
| 0x0E | u16 | frame duration in ms (33 → ~30 fps) |
| 0x10 | u16 | width (320; CREDITS.MAD 160) |
| 0x12 | u16 | height (240) |
| 0x15 | u8 | quantiser scale |

The decoder is fed whole chunks (header included) straight from the native parse. FFmpeg's own
`ea` demuxer ends the file at `SCEl`, so `ffprobe` reports fewer frames when video chunks follow the
audio end (EALOGO: 87 instead of 94, INTROPC: 2395 instead of 2398); the native path decodes all.

## Files

| File | Frames | Size | Duration | Audio |
|---|---|---|---|---|
| EALOGO | 94 | 320×240 | 3.1 s | EA-XA 48000 Hz stereo |
| INTROPC | 2398 | 320×240 | 79.1 s | EA-XA 22050 Hz stereo |
| CREDITS | 403 | 160×240 | 26.6 s | none |
| 19 city clips (BARCELO … TRON) | 215 | 320×240 | 7.1 s | EA-XA 22050 Hz stereo |

`f99-audio-extract` writes `audio.wav` and the first N frames as PNG (`--frames N`, default 3).

## Open questions
- Meaning of the 0x5555 field; MADm vs MADe difference is handled inside FFmpeg (not re-derived here).
