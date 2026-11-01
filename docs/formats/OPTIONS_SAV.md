# user\options.sav / user\default.sav

Status: **fields mapped** (FIFA99.EXE v1.1). Parser/writer and sim mapping: `gameplay/src/options.cpp`
(`OptionsBlock::defaults/parseOptionsSav`, `toSimOptions`); FOPTION screen `ui/src/screens/options_saves.cpp`;
tests `tests/test_frontend_gameplay.cpp`. Functions: `Options_load` 0x43B0E8, `Options_save` 0x43B43C (raw block),
defaults 0x44E200 (+0x44E234/0x44E264/0x44E294), apply 0x44E330/0x44E4A4/0x44E5A4/0x44E610. `default.sav`
(0x43B2A0/0x43B4C8) is a different 12-byte file: four u16 default-team values then `AFIF` at +8 — which is why
its loader checks +8.

## Layout

Raw image of the 0x39-byte block at 0x633023 (file offset N = address 0x633023 + N). Four such blocks are
contiguous: 0x632F78 (snapshot for 0x44E654 diff copy-back), 0x632FB1 (per-match block written by the stadium
screen; used instead of the main block when 0x632FBA is set, 0x44E908), 0x632FEA (match working copy), 0x633023.
0x44E330/0x44E4A4 read most bytes as `dword [addr] >> 24`, i.e. the byte at addr+3.

| Offset | Field (FOPTION tab: label FCLG index) | Values / default | Applied to |
|---|---|---|---|
| 0x00, 0x04 | magic `AFIF` twice | | checked by the loader |
| 0x08 | game mode (0x63302B) | see GAME_MODES.md | |
| 0x09 | valid flag | 1 | |
| 0x0A | GAME: Difficulty (0x2E1) | Amateur/Professional/World Class, 0 | 0x65EEFC |
| 0x0B | GAME: Offside (0x67B) | on/off, 1 | 0x65EF54 bit 1 |
| 0x0C | GAME: Injuries (0x4B9) | 1 | bit 2 |
| 0x0D | GAME: Bookings (0x196) | 1 | bit 0 |
| 0x0E | GAME: Referee Strictness (0x787) | Defined/Random, 1 | random: 50 + rand%31 |
| 0x0F | GAME: strictness slider SLI2 | 0..100, 50 | 0x65EF50 |
| 0x10 | GAME: Substitutions (0x905) | 3/5/Unlimited, 0 | 0x65EEE8 = 3/5/9999 |
| 0x11 | GAME: Fatigue (0x38A) | 1 | 0x65EEF4 |
| 0x12 | GAME: Game Speed (0x415) | Normal/Fast/Faster/Fastest, 0 | 0x65EED0 |
| 0x13 | GAME: Kit Clashing (0x4F3) | 1 | |
| 0x14 | ? | 1 | open |
| 0x15, 0x16 | ADVD: Field / Stadium Detail (0x38D, 0x8E4) | 1 | |
| 0x17 | ADVD: Screen Size slider SLI1 (0x84C) | 0..10, 10 | |
| 0x18 | ? | no default; working copy +0x18 == 1 tested at 0x42565B | open |
| 0x19, 0x1B, 0x1D, 0x1F | ? (precede each volume) | 1 | open |
| 0x1A, 0x1C, 0x1E, 0x20 | ADVD: Music, Commentary, Game SFX, Menu SFX (0x615, 0x20E, 0x411, 0x598) | 0..100 step 10; 80, 70, 80, 80 | 0x44E5A4 channels 1, 2, 3, 0 |
| 0x21 | stadium code (stadium screen, table 0x58E04C) | | |
| 0x22 | day/night (stadium screen) | 1/2 | 0x65EF10 (not for modes 8..11) |
| 0x23 | MACH: Half Length (0x479) | 4/6/8/10/20/45 min (6 = 120 "ACTION"), 0 | 0x65EEE0 |
| 0x24 | MACH: Language (0x515) | 0 Dutch, 1 English, 2 French, 3 German, 4 Italian, 5 Brazilian, 6 Spanish, 7 Swedish; install language | 0x4A8180 |
| 0x25 | MACH: Auto Replay (0x145) | 1 | bit 5 |
| 0x26 | MACH: Clock (0x20A) | Continuous/Out of Play, 0 | 0x65EEDC |
| 0x27..0x29 | MACH: Time Display, Score Display, Visual Indicators | 1 | |
| 0x2A | MACH: Radar (0x775) | 0 | |
| 0x2B | MACH: Player Numbers (0x6F0) | 0 | |
| 0x2C | MACH: Out of Play Cinemas (0x68A) | 1 | bit 6 |
| 0x2D | MACH: Weather (0x9E1) | Clear/Rain/Snow/Hot/Sleet/Random, 0 | 0x65EED4 (5 = rand%5) |
| 0x2E | MACH: Camera (0x1E3) | Tele/Ball/Action/Shoulder/Tower/Sideline/Goal/Stadium, 0 | |
| 0x2F..0x38 | ? (restored by the save loader; +0x30 used as a bit mask at 0x4023F0) | | open |

The loader copies only +0A..+14, +23, +25, +26, +2C and +2D from the file; everything else keeps the defaults.

Sample (`options.sav`, hex):

```
41 46 49 46 41 46 49 46  00 01 00 01 01 01 01 32  AFIFAFIF.......2
00 01 00 01 01 01 01 0A  00 01 00 01 00 01 50 01  ..............P.
50 00 00 00 01 01 00 01  01 01 00 00 01 00 00 00  P...............
00 00 00 00 00 00 00 00  00                       .........
```

## Related user files (strings in the exe)

`user\game%04.4d.sav` (saved competitions, 0x43A09C/0x43A168/0x43A2D0), `user\replay%02.2d.sav` (replays,
0x436788/0x43B9D4), `user\custom.db`, `user\cusplyr.db`, `user\tmmng.db`, `user\xfer.db`, `mltset.dat` /
`mltdir.dat` (network play: the 104-byte sample `user/mltset.dat` holds a 1-byte value followed by the
NUL-padded strings "Machine Name" at 0x01 and "Game Name" at 0x47 — layout from the sample only, unverified
against code).

## Open questions

- Bytes 0x14, 0x18, 0x19/0x1B/0x1D/0x1F, 0x2F..0x38.
