# CMAP — per-corner colour maps (.LM), plus SKIN.SHD and RPARMS.DAT notes

Parser: `f99::formats::CmapFile` in `formats/include/f99/formats/pcmd.hpp`. Test: `tests/test_pcmd.cpp`.
Confidence: **C** confirmed, **S** strong hypothesis, **U** unverified.

## CMAP (`DATA/PLAYER/MODELS/CMAP.BIG`: `shi/hig/med/low/slo.lm`)

**Correction (C, `Model_blendCornerColours` 0x40E0C8, see ../MATCH_RENDERING.md):** the colours are
**corner-major** — 4 RGBA per corner, one per light direction — not 4 consecutive sets. The exe blends two
directions by the player's heading and recolours the 4 skin tones with the SKIN.SHD curves (SKIN.SHD = exe
table 0x57C150). The "sets" wording below describes the header only.

| Off | Type | Meaning | Conf |
|---|---|---|---|
| 0 | char[4] | `CMAP` | C |
| 4 | u32 | total file size | C |
| 8 | char[4] | version `" 001"` | C |
| 12 | u32 | number of colour sets (4 in every file) | C |
| 16 | u32 | colours per set | C |
| 20 | u8[4] × sets × count | colours, set-major | C |

The colour count equals the total number of polygon corners (file order: nodes, polygons, corners)
of the same-named player model in `HMLSH.BIG` — 9133, 6651, 1680, 540, 282 for shi/hig/med/low/slo (C,
checked by test_pcmd). The `.xxx` / `.lm` names are paired in the executable's asset tables
(`shi.xxx`/`shi.lm`, `hig.xxx`/`hig.lm` …) and a `"skin lmap"` string sits next to them (C).

Meaning: precomputed per-corner light colours ("light map", S). All alpha bytes are 0xFF; RGB are
near-grey tints that differ per set — e.g. `shi.lm` per-set means (164,162,165), (151,150,162),
(191,197,207), (175,180,194) — so the 4 sets are probably lighting conditions (day/night/weather,
U). `hig.lm` is almost entirely black (sets 0, 2, 3) with set 1 flat (54,54,54): either unused for
that LOD or combined additively (U). Byte order is **B,G,R,A** (C: `Lm_convertColours` 0x40DF60 passes byte 2
as the red/hue-0 channel to `Rgb_toHsv` 0x40D9E0 and repacks A<<24|R<<16|G<<8|B).

The exporter does not apply CMAP colours (how the game combines them with textures and the
model's own corner colours is unknown).

## SKIN.SHD (`DATA/PLAYER/MODELS/SKIN.SHD`, 121 bytes)

113 bytes + `\0cRC` trailer. Byte 0 = 0x0D, then from offset 1 twenty-eight little-endian i32:
`10, 465, 80, 260, 175, -105, 210, 16, 275, -25, 265, 225, -25, 285, 17, 370, 30, 205, 255, 75, 75, 7,
369, -20, 225, 240, 22, 255`. No string `skin.shd`/`.shd` exists in the unpacked `FIFA99.EXE`
(rip; the CD `Fifa99.exe` is Petite-packed and was not inspected), so the file appears unused (S). Meaning U.

## RPARMS.DAT (`DATA/BE/RPARMS.DAT`, 3548 bytes)

3540 bytes + `\0cRC` trailer. Loaded through slot 0 of the executable's asset table
(`FUN_00409eec` sets the name, `FUN_00409fc8` builds the path and loads it); the consumer was not
traced. Content: starts `u32 80, u32 205`, then irregular records mixing small integers that look like
screen coordinates (230,40 / 242,25 / 239,35), 0xFF/0xFFFFFFFF flags and float32 constants
(0xBEBDEEF1 = −0.371 occurs 14 times at spacings 36/44/120/988). Not a model or animation format;
structure U.
