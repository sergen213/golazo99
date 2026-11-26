# RefPack (QFS) — EA LZ77 compression

Implementation: `formats/src/refpack.cpp` (`f99::formats::refpack::decompress`, `isCompressed`,
`uncompressedSize`). Header sizes are **big-endian**.

## Header

| Bytes | Field |
|---|---|
| 0 | flags: `0x10` base; bit 0 (`0x11`) = a compressed-size field precedes the uncompressed size; bit 7 (`0x90`) = sizes are 4 bytes instead of 3 |
| 1 | `0xFB` |
| … | [compressed size, 3/4 bytes] uncompressed size (3/4 bytes) |

Detection: `byte1 == 0xFB && (byte0 & 0x3E) == 0x10`. Only `10 FB` (3-byte uncompressed size) occurs in
FIFA 99: `DATA/BE/FLRLITE.PAK` (→ SHPI), `DATA/BE/MODELS2.PAK` (→ BIGF of PCMD models) and the pixel
data of 171 compressed FSH bitmap records (types 0xED/0xFB/0xFD). Confidence: confirmed (all decode
to exactly the declared size; FSH outputs match `w·h·bpp/8`).

## Opcodes (`b0` = first byte)

| b0 range | Length | Literals copied first | Match length | Match distance |
|---|---|---|---|---|
| `0x00–0x7F` | 2 | `b0 & 3` | `((b0 >> 2) & 7) + 3` | `((b0 & 0x60) << 3) + b1 + 1` |
| `0x80–0xBF` | 3 | `b1 >> 6` | `(b0 & 0x3F) + 4` | `((b1 & 0x3F) << 8) + b2 + 1` |
| `0xC0–0xDF` | 4 | `b0 & 3` | `((b0 & 0x0C) << 6) + b3 + 5` | `((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1` |
| `0xE0–0xFB` | 1 | `((b0 & 0x1F) + 1) * 4` | — | — |
| `0xFC–0xFF` | 1 | `b0 & 3`, then stop | — | — |

Matches may overlap their output (byte-wise copy). The decoder throws `FormatError` on truncated
input, a distance beyond the output, output beyond the declared size, or a final size mismatch.
Trailing bytes after the stop code are ignored (FSH records are padded).

The game's own compressor is `FUN_004a83b0` (`cmn\ref.c`) in `FIFA99.EXE` (per ExeRE); its decoder used by the
save loader is 0x479360. The port's `refpack::compress` (10 FB, greedy hash-chain LZ77 over the four opcode
forms, 128 KiB window, matches up to 1028) is not byte-identical to 0x4A83B0; it is checked by round trip and by
the exe's decoder in `reverse/gameplay/oracle/osave.py` (SAVEGAME.md).
