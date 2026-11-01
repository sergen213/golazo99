# FFN — EA "FNTF" bitmap font

Parser: `formats/src/ffn.cpp` (`f99::formats::FfnFont`). Export: `f99-extract` writes
`<font>.png` (atlas, white + alpha) and `<font>.json` (header + glyph metrics).

All integers little-endian. 47 loose fonts on the CD (`DATA/FE`, `DATA/FEART/GLOBAL`,
`DATA/BEART/GLOBAL`, `DATA/PLAYER/TEXTURES`) plus 116 inside BIG archives; all parse.

## Header (32 bytes)

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 4 | magic `FNTF` | confirmed |
| 4 | 4 | declared size | confirmed; = atlas end for most fonts, but 2–14 bytes short of it in `ERAS*BI`, `HJNUM`, `MJNUM` (bytes are present in the file, so the parser ignores this field) |
| 8 | 2 | version, always 100 | confirmed value |
| 10 | 2 | glyph count (224, 214, 209, 96, 10 observed) | confirmed |
| 12 | 2 | flags: 1 (ERAS), 9 (TRIP, FONT1, TIMES, *JNUM), 0 (ERAS*BI), 11 (PSYCHO) | meaning unknown |
| 14 | 4 | zero | observed |
| 18 | 2 | line height in pixels (6..79, grows with point size) | strong (renders correctly) |
| 20 | 2 | glyph table offset, always 0x20 | confirmed |
| 22 | 6 | zero | observed |
| 28 | 4 | atlas record offset = 0x20 + 11·count | confirmed |

## Glyph record (11 bytes)

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 2 | character code (cp1252; 32..255 or 48..57 for jersey digits) | confirmed |
| 2 | 1 | width | confirmed |
| 3 | 1 | height | confirmed |
| 4 | 2 | atlas x | confirmed |
| 6 | 2 | atlas y | confirmed |
| 8 | 1 | advance | strong |
| 9 | 1 | x offset (signed) | strong |
| 10 | 1 | y offset from line top (signed) | strong |

"Strong" = a test string rendered with these semantics (`advance`, `xOffset`, `yOffset` relative to
the line top) produces correctly kerned text with consistent baselines and descenders
(ERAS20/ERAS36/TRIP12B/HJNUM).

## Atlas

A bare FSH bitmap record (see FSH.md) of type **0x7A, 4 bits per pixel, high nibble first**, with no
palette attached; the nibble is glyph coverage (exported as alpha = v·17 on white). The nibble order
was verified by rendering the atlas both ways: only high-nibble-first produces legible glyphs.

## Notes

- `DATA/FE/ERAS11I.FFN` is not a font: it is a BIGF archive of the FE fonts that recursively contains
  `eras11i.bak` copies of itself (three levels), apparently a build-tool accident. Its members parse.
- Loose fonts end with the CD `\0cRC` trailer (preceded by zero padding to 4 bytes).

## Open questions

- Meaning of the flags word; whether glyphs outside the table fall back to a default character.
