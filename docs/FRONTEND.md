# Front end (interactive screens)

Code: `ui/src/frontend.cpp` (runtime), `ui/src/screens/*.cpp` (controllers, one per exe handler registered
by `0x485F34(name, handler)`), `gameplay/` (state), `app/frontend.cpp` (`fifa99 --scene frontend`).
Tests: `tests/test_frontend_flow.cpp`, `tests/test_frontend_gameplay.cpp`, `tests/test_frontend_season.cpp`
(league season / custom league with play hand-off / custom cup / Dream League to the end),
`tests/test_frontend_teamsave.cpp` (transfers, team-management edits, SAVEGAME/LOADGAME, original save export/import with
all four user tables, user\*.db files, RefPack round trip), `tests/test_frontend_tactics.cpp` (tactics block 0x52168C,
validator/packer 0x5230D0/0x523460 and the TM line edit 0x525A80 against unicorn oracle dumps
`reverse/gameplay/oracle/otactics.py` / `otm.py`, asserted as hashes) (`tests/frontend.cmake`; ctest takes
`F99_GAME_DIR` from the cache or the environment at configure time). Scripted screenshots: `/mnt/2nd4TB/FIFA99/generated/frontend/shots/`.

## Runtime (exact unless noted)

- Layout `Message` lines are executed as the exe's object dispatcher does (grammar 0x488104): an object receiving
  `trigger` with matching key mask and input mode (8th field: 0/1, anything else = any) sends `send` to
  the target (`0` = screen handler, `this`, object name, `GRPn` = group's last hilited member). Object ops
  implemented: OM_HILITE/SHOW/HIDE/ENABLE/DISABLE/SWITCHMODE/BUTTON_UP/BUTTON_DOWN, OMLIST_CUR*/LINE*,
  OMPICT_SETSHAPENO, OMTEXT_SETTEXTID, OMCHECK_SETSTATUS, OMSLIDE_INCREASE/DECREASE; 9th field plays the FESFX.
- Screen handlers get `ScreenMsg{SM_*, sender, key, param1, param2}`; unhandled SM_GOTO_SCREEN follows the
  recovered exe edge (`exeScreenGraph`). Every input also reaches the screen as SM_BUTTON_DOWN/UP.
- Runtime text ids (OMTEXT_SETTEXTID / OMBUT_SETTEXTID) are FCLG string indices (0x45C374), unlike layout `TEXTID`.
- Lists (type 4): FORMAT columns (`w` width, `x` offset, `a[lcr]`, `c` colour, `{...%s...}`), NUMCOLUMNS x NUMLINES
  window, hilite colour for the selected item of the focused list. Strong (matches the original look), list
  internals (OM_SWITCHMODE input modes, auto-repeat) partial.
- MESSAGE pop-up (0x487710 / 0x487D44): text word-wrapped at 261 px into LIN1..LIN5, BTN1/BTN2 return 0/1 via
  SM_DIALOG_RETURN. Button-set variants (ebx 1/2/4/7/8) are reduced to one/two buttons — partial.
- FE clock 0x45C22C = 1/100 s; `tick(ms)` advances it.
- Input RNG: the exe's front-end/menu draws use 0x466FD0 — the same generator as Rng_next 0x4BB000 (key
  "ArCaDe-CoInOp" 0x570048) with its own state 0x580DD0, seeded by 0x466FA0 from rdtsc at start-up (0x43AA06).
  `Game::random()` is that generator (lazily seeded from `Game::seed`: the windowed app uses the clock, scripts and
  tests a fixed seed). Draw sites: weather 0x44E47F (d%5), referee 0x44E559 (50+d%31), demo mode 0x4A9A5B (half
  length 2, weather d%5, stadium d&0xF, time d%3), match seed 0x40A3A2, demo teams 0x4AE548, one-off competition
  0x4AE6C4 (six lanes), fill-random 0x52703C, competition lanes, human pick 0x4F3878, STEAM tick 0x4F3347.
- Pop/replace sends SM_PURGE then SM_DESTROY (0x486B30 / 0x485EB8); FTEAM/GTEAM/TTEAM create the one-off
  competition (0x4AE6C4: type 0x16 demo, 0 friendly/highlights, 3 golden goal, 2 training) on SM_PURGE.
- Pointer SM_BUTTON_DOWN/UP carry the 640x480 position in param1/param2 (formation pitch hit tests).
- Formation pitch (type 15, class 0x5103AC..0x511F20): FID field shape, GID/GHLID (keeper) or PID/PHLID players
  centred on positions from screen code, NUMBERS shirt numbers at FONTXY, arrow AID<n> at AXY<n> (0x511240).
- Mouse is primary (hover hilites, press/release = OM_BUTTON_DOWN/UP + FEJ_MOUSEL). Keyboard: arrows, Enter/Space =
  FEJ_BUTC, Backspace = FEJ_BUTZ — **untraced** (Input_readKeyboard 0x42E2D0 mapping not read).
- Rendering: the draw list is CPU-composited (`ui::composite`, original FFN fonts and blending) into one 640x480
  texture drawn by the SpriteBatch. Button shape sets: every FNAME line (LAY, INC, VIS order) is one set
  (0x50D930, count +0xAC, current +0xAD; OMBUT_NEXTSET 0x50E1D1 wraps at the count); screens set the current set
  with `Screen::setShapeSet` (x STADIUM value icons; the competition picker BTNn state is still untraced). Bars
  (type 5) without `SCALABLE=1` draw FSH entry `value*count/MAXVALUE - 1` (0x50D468, MAXVALUE default 100),
  anchored by DIRECTION (0x50D458: 1 right edge, 2 bottom edge); SCALABLE bars draw the whole shape (clip by value
  not modelled). Image message 0x57 (shape by tag, 0x51753C) and 0x4F (palette entry recolour, 0x517868) are
  modelled for paletted shapes. Open: 8-bit shapes with a 0x2A palette whose RGB equals alpha (e.g. Ehilite.fsh
  option value fields) look lighter in the original than with plain alpha blending — measured fit is
  white×alpha; the exe path producing it (palette helpers 0x449E14/0x449F0C) is **untraced**.
- Scripted input: `fifa99 --scene frontend --fe-start SCREEN --fe-script 'click:FRBN;wait:30;shot:a.png' --screenshot out.png`
  (steps click/move/clickxy/key/wait/goto/shot; 20 ms per frame).
- Audio: AudioSink hooks (`sfx`, `music`) exist and FESFX ids from messages are emitted; the app does not attach
  a sink yet and the FE music/SFX files are **untraced** (0x4ADFAC / 0x4ADF98 music hooks).
- Match hand-off: `takeMatchRequest()` yields `gameplay::MatchSetup` (competition modes set `competitionFixture`
  and call `beforeUserMatch`); `app/frontend.cpp` plays it (docs/MATCH_PLAY.md), folds the result back with
  `gameplay::ingestResult` and calls `FrontEnd::matchFinished(played)`, which resumes on the mode's table screen
  (Dream League ESTAND, leagues SLEASTND, cups SCUPSTND/SCPKNOC) or MATCHSEL. The exe's post-match return path
  (trophy cut-scene 0x4AF920 → 0x4AAAA8, SFLOAD/EFLOAD) is **untraced**; `matchFinished` is the reduction.

## Screens

| Screen | Handler | Status |
|---|---|---|
| LEGALSCR | 0x4FA0C0 | exact (5 s, then video 0) |
| FEVIDEO | 0x4F9EE0 | partial: sequencing exact (0x4F9E44: ealogo → intropc → title; club intros → mode loading screen), MAD playback not wired (video ends on first tick) |
| TITLE | 0x4FA180 | exact (PRES blink 1.0/0.5 s, any button → matchsel, 30 s → demo with teams 0x4AE548 and one-off competition 0x4AE6C4) |
| MATCHSEL | 0x4EBD74 | exact: 12 icons + icon bar, modes per icon, 300 s idle → attract, quit dialog FCLG 0x11C; busy-loader disabling of MLBN/HLBN/IC07 (0x459B84(0xC)) not applicable |
| FTEAM / GTEAM / TTEAM | 0x4ED9C8 / 0x4EDC88 / 0x4EDF34 | partial: league lists (14 ids 0x586424, per-language order 0x48DC58), team lists sorted by 0x4A9588 (full name, first letter folded by 0x5876A4), name fitting 0x51F564, defaults 0x4AE39C, forward/back exact; big flags LEG1/LEG2 (0x4AE660 → 0x48DD34, table 0x586504), team swatch FLG1/FLG2 (0x51F8B5: national "%04d", clubs "0000" recoloured with kit colours 0x48D9D0 / palette 0x5863BC), rating bars (0x4AE240 → 0x48D6B4 from the 0x4ABD90 squad averages +0x4A..+0x4E); custom.db / cusplyr.db overrides not applied; golden-goal target and training drill selection untraced; IC05 save-default-teams dialog not wired |
| FSTADIUM/ESTADIUM/GSTADIUM/SSTADIUM | 0x4EC580 | partial: all six rows (half length, weather, speed, stadium 19 rows 0x58E04C, difficulty, day/night) write the per-match block 0x632FB1 exactly; default stadium = home team's +0x71 (0x48D630/0x4EC637); STAD name, PICT P001+row (0x4ECFA0), NEXT "home v away" (0x4ED010, FCLG 0xA3F); value icons = button shape set per value (0x4ECF58) |
| FCONTROL/… | 0x465E48 | partial: local device sides only (network/8-machine model untraced); CN<side><row> icons (KEYB device 0 / GPAD) and HL highlights shown only for assigned slots, TMM1..4 hidden off-network (0x465D7C / 0x4659BC / 0x465C94); FLG swatches reuse the FTEAM swatch (FCONTROL setter not located); IC03 → mode loading screen |
| FLOAD/ELOAD/… | 0x4ED4BC | partial: first SM_TICK requests the match, then `matchFinished` (see runtime) |
| MLTIPLYR | 0x4FBA58 | shown, connection buttons disabled: network play out of scope |
| FOPTION | 0x491F28 | exact rows/labels/values for MACH/GAME/ADVD (row table 0x493428, painters 0x49294C..), arrows 0x493088/0x493130, sliders, commit/discard/defaults dialogs; IC05 saves options.sav; in-game / network-client row hiding not applicable |
| MESSAGE | 0x487D44 | partial (see runtime) |
| (engine) | 0x4AA5C0 … | competition engine exact and oracle-verified (GAME_MODES.md); `ingestResult` feeds human matches (0x52E600/0x4A9E10/0x52E3DC). |
| SEASMENU | 0x4F5904 | exact: CUP1 → mode 10 SPFTEAM (European cups), CUP2 → mode 8 SCPCREAT, LEG1 → mode 11 SPFTEAM (12 national leagues, type table 0x4F3AC0), LEG2 → mode 9 SLECREAT |
| SLECREAT / SCPCREAT | 0x4F81E0 / 0x4F6344 | partial: defaults 0x4F61E0 and setup fields exact, commit 0x4F7E50; the dependent-list fix-ups (0x4F7378/0x4F7210/0x4F729C/0x4F7338/0x4F725C/0x4F8084) are reduced to rebuilding every list with clamping |
| STEAM / SPFTEAM / ETEAM | 0x4F3128 / 0x4F3B48 / 0x4F2B6C | partial: team picker module (0x526xxx), BTN human/CPU toggles, CPUS (FCLG 0x121), routing exact (SPFTEAM mode 10 bracket rule with the 8 team ids). Picker button shape sets not modelled (human/CPU shown by name colour); league team lists sorted by id; draws use the input RNG 0x466FD0 (fill-random 0x52703C, lanes, human pick 0x4F3878, one draw per SM_TICK 0x4F3347) |
| EGROUP / SCGROUP / SCPBRACK | 0x4EEF78 / 0x4F9774 / 0x4F8EE4 | exact routing: RND1 RANDOMISE 0x4ABB24 (refused at 100, FCLG 0xA16), SCGROUP → SCUPSTND, SCPBRACK → SCPKNOC (0x4F970C), back → STEAM/SPFTEAM |
| standings S*/E* (SLEASTND, SCUPSTND, SFLESTND, SCPFSTND, ESTAND, EFINSTND) | 0x4F1520 | exact state 0x6796B8 and forward/back routing, IC10/11/12/13/05/08; rating bars 0x48D6B4 **untraced** |
| SFIXTURE / EFIXTURE | 0x4AE890 | partial: all fixtures in date order (paging 0x4AB290/0x4AB2A4 not modelled), SIMU dialog FCLG 0x11F + result message, forward 0x4AF1C0 exact; next-match header simplified |
| results / charts (S/E) | 0x4FDC04, 0x4FD534 / 0x4F0564, 0x4EF594 | partial: content from the engine accessors; layout details simplified |
| SCPKNOC/SCPFKNOC, EFSTPLAY/ESTDPLAY | 0x4F5C54 / 0x4F1F24 | partial: knockout lists and routing; AREA bracket drawing (type 17) **untraced**; trophy cut-scene → MATCHSEL |
| TMMENU | 0x48E4B4 | exact: screen table 0x58654C (TRAN → tmtranfr, KICK → tmkickrs, IGMS → last IGM tab 0x66C748, STRT → tmstart), league/team lists, module reload 0x48E3F4 (0x52507C) on init / team change with FELD; dialogs via 0x487710: IC05 FCLG 0x827 → 0x521344 → 0x43B578 (xfer.db + tmmng.db, mask 3), RSTT 0x7A0 → delete the team's tmmng record (0x4A89A8), IC14 0x79A → clear tmmng (0x4A8F3C 0x5874F4), RSTA 0x79C → clear xfer (0x4A8F3C 0x5874C8) |
| TMTRANFR | 0x4EE12C | partial: two league/team/squad panels, bankrolls, checks 0x52D084 with FCLG 0xA0D/0xA03/0xA21/0xA0A/0xA0E, perform 0x52CFE4. The exe's drag-and-drop (0x4EE910/0x4EEA14) is replaced by select-a-player → same confirm; position column "%c." blank |
| TMSTART, TMFORMA, TMSTRATG, TMPOSITN, TMKICKRS | 0x490D0C, 0x49012C, 0x490980, 0x48F8C4, 0x48F054 | data exact (gameplay/tm_editor: module [0x592FB0] load 0x52507C, line edit 0x525A80 + 0x5255EC, mentality 0x4908C8/0x525FA8, swap 0x525FD8, takers 0x526094, dirty 0x5256A8, save 0x525668 → 0x523460, revert 0x52576C; tactics block 0x52168C and record layout traced, oracle-verified). Screens: IGMT/BTL2/BTR2 preset 0x48FC68, FORM/BTL1/BTR1 tabs (forma → positn → stratg), TMFORMA TXT3..8 + BAR/BTN (0x48FF3C, option labels 0x3BD/0x2DE/0x915, IGM1..3 "%d-%d-%d"), TMSTRATG BUT1/BUT2 + BAR1 shape + IGM1..3 {4,2,0,-2,-4}, TMKICKRS BARS/BRS2 + LST1 (rows 0x586584), TMSTART pick/swap rules 0x491C98 + ICON pitch/attribute toggle + AR01/AR02 attribute columns (0x586640), forward auto-save 0x49066C (FCLG 0xA1F when tmmng.db is full) / back "Cancel Changes?" (FCLG 5) 0x490618. Reductions: player row texts come from the team widget's row callback (0x51EFB0 module, not ported): rows here are shirt / name / position (0x48F600) [/ status — inferred]; card shapes YE/RE hidden; FELD drag converts pixels with the player-shape scale (the exe keeps float offsets, 0x525EC0) |
| PLYREDIT / TEAMEDIT | 0x4F4E7C / 0x4F437C | **exit only** (→ MATCHSEL); cusplyr/custom packers untraced |
| LOADGAME / SAVEGAME | 0x4FC964 / 0x4FD0A4 | partial: 100 native slots (TEAM list, "Empty" FCLG 0x321), overwrite 0x66F, "Game Saved" 0x414 / errors 0x32F/0x32E, load route 0x4FCDF4 exact; right column (header "home v away") blank |
| LOADHIGH | 0x4FE2D4 | exact for the no-highlights case: HIGH filled by 0x4FE574 with OMLIST_GETMAXITEMS = 128 rows (list default NUMITEMSH 1 × NUMITEMSV 0x80, 0x511924/0x51192D/0x511FF0), "Empty" FCLG 0x321 with item status 4; IC06 → FCLG 0x33C (0x4FE648). Highlight files exist only through the in-match replay saver (0x4292DB/0x4294E6 → 0x43B9B8 table of 100 × 0x24), which the native match lacks, so no row can be loaded; loading a reel (0x4FE648: teams 0x48D690, stadiums 0x48D630, one-off competition 0x4AE6C4 type 0, mode byte header +0x28 → screen) is therefore unreachable |
| CREDITS | 0x4FE7D8 | exact text sequence: DATA/FEART/CREDITS.TXT parsed by 0x4FEDF8/0x4FF048 (fields split on tab/newline; field 0 non-zero = new block titled by layout textID 0x48D4C0, field 2 = name), pacing 0x4FEABC (12 ticks then page 0x4FEBF0 + fade in, 38 ticks then fade out; title fades with its block), FAD2 font 8 for blocks 0x43..0x46 else 5, 10 names per page, end + 1 s → matchsel; Esc / mouse / IC02 → matchsel. Fade text objecttype 22 (0x51D004) implemented: VIS FONTID/ALIGN/LINEHEIGHT/FADESPEED/TEXTCOLOURID, alpha (step+1)·255/FADESPEED. VIDE background video 23 (0xCF/0xD1/0xD0) not played — see FEVIDEO |
| DEBUGGER | 0x4FF138 | not reachable in the retail exe: its name string 0x575AD0 is referenced only by the registration 0x4FF124 and no goto names it (the DATA/FEART/DEBUGGER layout ships unused); not ported |

Exe data used at run time comes only from committed generated tables: `ui/src/exe_tables.inc`,
`ui/src/exe_screen_graph.cpp`, `gameplay/src/exe_tables.inc` (generator `reverse/gameplay/exe_tables.py`).
