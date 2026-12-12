# FSH — EA "SHPI" shape/texture container

Parser: `formats/src/fsh.cpp` (`f99::formats::FshFile`, `decodeFshBitmap`). Export: `f99-extract`
(PNG per bitmap + `fsh.json` with all header fields).

Used by: loose `.FSH`, `DATA/BE/FLRLITE.PAK` (RefPack-wrapped), `DATA/STADIUM/ADBOARD.NEW`, members
of `.BIG`/`.VIV` archives, and (as a bare bitmap record without the SHPI wrapper) FNTF font atlases.

All integers little-endian.

## File header (16 bytes) + directory

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 4 | magic `SHPI` | confirmed |
| 4 | 4 | declared total size | confirmed; loose CD files are 8 bytes longer (`\0cRC` trailer, see ASSET_INVENTORY.md), 417 of 1735 differ |
| 8 | 4 | entry count | confirmed |
| 12 | 4 | directory id: `GIMX` (1713 files) or `MATT` (10) | confirmed values, meaning unknown |
| 16 | 8·n | entries: 4-byte tag + u32 absolute offset | confirmed |

Usually the first record follows the directory directly; `BEART/GLOBAL/NULL.FSH` has 48 bytes of
`TIME/DATE/NEXT/SUBT` text there and the `*LOAD*.BIG::*loading.fsh` files 4 zero bytes. The parser
does not assume contiguity.

## Record chain

Each entry starts a chain of records. Record header:

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 1 | type (bit 7 = RefPack-compressed pixel data) | confirmed |
| 1 | 3 | offset of the next record relative to this one, 0 = last | confirmed |
| 4 | 2 | width (palettes: entry count) | confirmed |
| 6 | 2 | height (palettes: 1) | confirmed |
| 8 | 2·4 | misc[0..3], signed: centre x, centre y, position x, position y | strong (values like −6/−20 on cursor/line sprites) |

misc[3] bits 12..15 hold the mip count on the mipmapped pitch textures (`0x8000` on CD
`PITCH_?M.FSH`, `0x9000` in the patch), but `PALJER.FSH` stores negative y positions (`0xFFF6`) in the
same field. The parser therefore only counts mip levels that actually fit after the base level,
capped by that nibble: both pitch versions give 8 levels (256→1). Only the base level is decoded.

A chain can continue into another directory entry: `FEART/DEFAULT/MOUSE.FSH` bitmaps `ptr0`/`ptr1`
link to the palette-only entries `!tr0`/`!tr1`. Those two entries (first record = palette) are the
only "palette-only" entries on the disc. No bitmap without an attached palette was found, so no
global `!pal` fallback is implemented.

### Bitmap types (all found on the CD + official patch)

| Type | Pixel format | Count (CD) | Confidence |
|---|---|---|---|
| 0x7B | 8-bit indexed | 9287 (38 compressed, 0xFB) | confirmed |
| 0x7A | 4-bit indexed, high nibble = left pixel | 2 (`DUMMY.FSH`) + every FNTF atlas | confirmed via font glyph shapes |
| 0x6D | 16-bit ARGB 4444 | 404 (44 compressed, 0xED) | strong (logos render correctly) |
| 0x78 | 16-bit RGB 565 | 74 | confirmed (pitch grass, photos) |
| 0x7D | 32-bit B,G,R,A bytes | 210 (89 compressed, 0xFD) | strong |
| 0x7F | 24-bit B,G,R bytes | 1 (+1 in patch) | unverified order (grey noise texture only) |
| 0x7E | 1555 | **not present** | decoder path untested |
| DXT 0x60/0x61 | — | **not present** | not implemented |

Pixel rows are packed (no row padding); record bodies are padded to an 8/16-byte boundary.
Compressed records (`type | 0x80`) hold one RefPack stream that inflates to exactly the base
level (`w·h·bpp/8`); attachments after it are uncompressed.

### Palette records

| Type | Layout | Count | Confidence |
|---|---|---|---|
| 0x2A | 32-bit B,G,R,A | 7946 | confirmed (French flag in `SMALFLAG.FSH`) |
| 0x24 | 24-bit **R,G,B** | 1332 | confirmed (national flags in `IGSMFLGS.FSH`, player faces) |
| 0x22 | 24-bit VGA 6-bit (0..63), assumed R,G,B like 0x24 | 7 | order unverified (grey samples) |
| 0x2E | 4 bytes: two varying bytes, a zero byte, alpha | 8 (4 on indexed bitmaps: `PRAC___F.FSH` crowd, `MANC___F.FSH` `ftun`) | **hypothesis**: per-texel weights for runtime team-colour tinting; exported naively as B,G,R,A |
| 0x2D / 0x29 | 16-bit palettes | not present | — |

Most pause-menu palettes (PM*.BIG, 0x24) declare **255** entries in a 768-byte record and use
index 255 for the transparent area around titles/buttons. The parser also treats index 255 as
transparent for 8-bit `BTN*` shapes with a full 256-entry RGB palette: `PMOPTION.BIG`'s `Matchfr.fsh`
uses it outside the curved tab in all three button states. Other full RGB palettes can use index 255
as a visible colour.

### Text attachments

Type 0x6F (835 records): u32 length at +4, text at +8 (e.g. `vpath=\r\nfname=bl00.TGA\r\nsname=bl00`,
art-pipeline metadata). Type 0x70 is handled identically but does not occur.

## Coverage

`f99-extract` / `test_fsh` over `DATA/` of the CD (loose, RefPack `.PAK`, BIG/VIV members, nested
BIGs): **1723 SHPI files, 9978 bitmaps, 0 failures**; official patch: 12 SHPI, 12 bitmaps, 0 failures;
installed rip `data/`: 1733 SHPI, 9988 bitmaps, 0 failures. Sample PNGs:
`/mnt/2nd4TB/FIFA99/generated/textures/{cd,patch}/…/<file>.png/`.

## Open questions

- Meaning of `GIMX` vs `MATT`, of the 0x2E palette bytes, and of misc[] for 3D textures.
- Whether index 255 is really a colour key in the game's FE renderer (check in the EXE).
