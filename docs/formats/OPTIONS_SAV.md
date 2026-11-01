# user\options.sav / user\default.sav

Status: **container identified, field semantics mostly open.** Evidence: FIFA99.EXE v1.1 functions
`Options_load` 0x43B0E8 (`options.sav`), `Options_loadDefaults` 0x43B2A0 (`default.sav`), `Options_save`
0x43B43C (`user\options.sav`), `Options_saveDefaults` 0x43B4C8 (`user\default.sav`); sample file
`rip/FIFA_99/user/options.sav` (57 bytes, 1998-11-09). No parser is provided yet because only the header is
confirmed.

## Layout

The file is a raw little-endian memory image of a byte-packed global block that starts at DGROUP/.bss
address **0x633023**; file offset N corresponds to address 0x633023 + N (confirmed: the loader copies file
offsets 0x0A, 0x0E, 0x12, 0x14, 0x23, 0x25, 0x26, 0x2C, 0x2D to 0x63302D, 0x633031, 0x633035, 0x633037,
0x633046, 0x633048, 0x633049, 0x63304F, 0x633050).

| Offset | Size | Field | Confidence / evidence |
|---|---|---|---|
| 0x00 | 4 | magic `AFIF` (u32 0x46494641) | confirmed: `Options_save` writes it to 0x633023, `Options_load` compares it |
| 0x04 | 4 | magic `AFIF` again | confirmed (0x633027); `Options_loadDefaults` checks the u32 at +8 of its buffer instead (default.sav may carry an extra 4-byte prefix — open) |
| 0x08 | 1 | game mode selector | strong: 0x63302B is read by ~40 functions; setter 0x44E8C4 switches on values 3, 8, 9, 10, 11 (loads competition data via 0x43B0AC); value 5 tested separately (0x427004); sample = 0x00 |
| 0x09 | 1 | (0x63302C) | written by the save-game loader 0x43A744; meaning open |
| 0x0A | 4, 4, 2, 1 | (0x63302D, 0x633031, 0x633035, 0x633037) | copied by `Options_load`; meaning open |
| 0x15–0x20 | | | not copied individually; open |
| 0x21–0x24 | bytes | (0x633044–0x633047) | 0x633047 read by 9 functions (front end + match); open |
| 0x25, 0x26 | 1, 1 | (0x633048, 0x633049) | copied by `Options_load`; open |
| 0x2C, 0x2D | 1, 1 | (0x63304F, 0x633050) | copied by `Options_load`; open |
| 0x2F–0x38 | | (0x633052–0x63305B) | written by 0x43A744 (save-game load) from a different record; open |

Sample (`options.sav`, hex):

```
41 46 49 46 41 46 49 46  00 01 00 01 01 01 01 32  AFIFAFIF.......2
00 01 00 01 01 01 01 0A  00 01 00 01 00 01 50 01  ..............P.
50 00 00 00 01 01 00 01  01 01 00 00 01 00 00 00  P...............
00 00 00 00 00 00 00 00  00                       .........
```

The many 0x00/0x01 bytes and the values 0x32 (50), 0x0A (10), 0x50 (80) are consistent with on/off toggles
and volume/slider settings, but no field has been tied to a menu item yet (hypothesis).

## Related user files (strings in the exe)

`user\game%04.4d.sav` (saved competitions, 0x43A09C/0x43A168/0x43A2D0), `user\replay%02.2d.sav` (replays,
0x436788/0x43B9D4), `user\custom.db`, `user\cusplyr.db`, `user\tmmng.db`, `user\xfer.db`, `mltset.dat` /
`mltdir.dat` (network play: the 104-byte sample `user/mltset.dat` holds a 1-byte value followed by the
NUL-padded strings "Machine Name" at 0x01 and "Game Name" at 0x47 — layout from the sample only, unverified
against code).

## Open questions

- Map each byte to its front-end option (difficulty, half length, camera, audio volumes, controls).
- Why `default.sav` is validated at +8 rather than +0.
