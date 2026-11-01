# BIG — EA "BIGF" archive (`.BIG`, `.VIV`, `GEN4TBLS.T`, `MODELS2.PAK` after RefPack, `ERAS11I.FFN`)

Parser: `formats/src/big.cpp` (`f99::formats::BigArchive`). Inventory/extraction: `f99-inventory`,
`f99-extract` (members to `<archive>.d/`, nested archives recursed).

Header and directory are **big-endian**.

| Offset | Size | Field | Confidence |
|---|---|---|---|
| 0 | 4 | magic `BIGF` (`BIG4` also accepted; not seen in FIFA 99) | confirmed |
| 4 | 4 | declared archive size | confirmed field, value unreliable (below) |
| 8 | 4 | entry count | confirmed |
| 12 | 4 | header size = offset of the first payload byte | confirmed |
| 16 | … | entries: u32 offset (absolute), u32 size, NUL-terminated name | confirmed |

Names use `\` separators in some archives; lookup (`BigArchive::find`) is case-insensitive and treats
`\` and `/` alike. The parser validates every `offset + size` against the buffer and ignores the
declared size.

## Declared size

Of the 152 archives on the CD (133 loose files + 19 nested members), 68 declare exactly the end of
their last payload; in the other 84 the declared size is 1–11 bytes *smaller* than the end of the last payload (e.g.
`AISCRIPT.VIV` 274847 declared vs 274848, `MOAI.VIV` −2, `ANIM.BIG` −2, `CREDITS.BIG` −8).
The last payload always runs exactly to the end of the data, so the difference is a header quirk of
the packing tool, not missing data; no rule (padding, entry count) explains the amount. Loose files
additionally end in the 8-byte `\0cRC` trailer that is not part of the archive.

## Contents (CD)

128 `.BIG`, 2 `.VIV`, 1 `.T`, 1 `.PAK` (RefPack-wrapped), 1 `.FFN`; 2635 members: FSH 1305, `01 0B`
animation/AI records 640, text (LAY/VIS/INC) 332, FFN 116, MIDx 42, PCMD 30, nested BIG 19, CMAP 5,
unidentified 146 (`AISCRIPT.VIV` `.SCI`/`.STI`, `GEN4TBLS.T` `.FMT`). `DATA/FE/ERAS11I.FFN` nests copies
of itself three levels deep.
