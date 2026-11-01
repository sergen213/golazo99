# Front end (interactive screens)

Code: `ui/src/frontend.cpp` (runtime), `ui/src/screens/*.cpp` (controllers, one per exe handler registered
by `0x485F34(name, handler)`), `gameplay/` (state), `app/frontend.cpp` (`fifa99 --scene frontend`).
Tests: `tests/test_frontend_flow.cpp`, `tests/test_frontend_gameplay.cpp` (`tests/frontend.cmake`).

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
- Mouse is primary (hover hilites, press/release = OM_BUTTON_DOWN/UP + FEJ_MOUSEL). Keyboard: arrows, Enter/Space =
  FEJ_BUTC, Backspace = FEJ_BUTZ — **untraced** (Input_readKeyboard 0x42E2D0 mapping not read).
- Rendering: the draw list is CPU-composited (`ui::composite`, original FFN fonts and blending) into one 640x480
  texture drawn by the SpriteBatch. Button shape sets (OMBUT_NEXTSET/PREVSET, multiple FNAME lines) are not
  modelled — affects value icons on x STADIUM.
- Scripted input: `fifa99 --scene frontend --fe-start SCREEN --fe-script 'click:FRBN;wait:30;shot:a.png' --screenshot out.png`
  (steps click/move/clickxy/key/wait/goto/shot; 20 ms per frame).
- Audio: AudioSink hooks (`sfx`, `music`) exist and FESFX ids from messages are emitted; the app does not attach
  a sink yet and the FE music/SFX files are **untraced** (0x4ADFAC / 0x4ADF98 music hooks).
- Match hand-off: `takeMatchRequest()` yields `gameplay::MatchSetup`; the app logs it (no match scene hook yet).

## Screens

| Screen | Handler | Status |
|---|---|---|
| LEGALSCR | 0x4FA0C0 | exact (5 s, then video 0) |
| FEVIDEO | 0x4F9EE0 | partial: sequencing exact (0x4F9E44: ealogo → intropc → title; club intros → mode loading screen), MAD playback not wired (video ends on first tick) |
| TITLE | 0x4FA180 | exact (PRES blink 1.0/0.5 s, any button → matchsel, 30 s → demo) ; demo teams 0x4AE548 not ported (defaults used) |
| MATCHSEL | 0x4EBD74 | exact: 12 icons + icon bar, modes per icon, 300 s idle → attract, quit dialog FCLG 0x11C; busy-loader disabling of MLBN/HLBN/IC07 (0x459B84(0xC)) not applicable |
| FTEAM / GTEAM / TTEAM | 0x4ED9C8 / 0x4EDC88 / 0x4EDF34 | partial: league lists (14 ids 0x586424, per-language order 0x48DC58), team lists (FCDB league order, name fitting full/short/abbr 0x51F564), defaults 0x4AE39C, forward/back exact; flags, rating bars (0x48D6B4), kits, golden-goal target and training drill selection untraced; IC05 save-default-teams dialog not wired |
| FSTADIUM/ESTADIUM/GSTADIUM/SSTADIUM | 0x4EC580 | partial: all six rows (half length, weather, speed, stadium 19 rows 0x58E04C, difficulty, day/night) write the per-match block 0x632FB1 exactly; stadium name shown; value icons (shape sets) and PICT picture not drawn |
| FCONTROL/… | 0x465E48 | partial: local device sides only (network/8-machine model untraced); IC03 → mode loading screen |
| FLOAD/ELOAD/… | 0x4ED4BC | partial: first SM_TICK requests the match, then MATCHSEL (post-match return screen untraced) |
| MLTIPLYR | 0x4FBA58 | shown, connection buttons disabled: network play out of scope |
| FOPTION | 0x491F28 | exact rows/labels/values for MACH/GAME/ADVD (row table 0x493428, painters 0x49294C..), arrows 0x493088/0x493130, sliders, commit/discard/defaults dialogs; IC05 saves options.sav; in-game / network-client row hiding not applicable |
| MESSAGE | 0x487D44 | partial (see runtime) |
| (engine) | 0x4AA5C0 … | competition engine exact and oracle-verified (GAME_MODES.md); `ingestResult` feeds human matches (0x52E600/0x4A9E10/0x52E3DC). Screens below still lack controllers. |
| SEASMENU, SLECREAT, SCPCREAT, STEAM, SPFTEAM, S*/E* standings/fixtures/results/charts, SCPBRACK, SCPKNOC, SCGROUP, ETEAM, EGROUP, EFSTPLAY/ESTDPLAY | 0x4F5904, 0x4F81E0, 0x4F6344, 0x4F3128, 0x4F3B48, 0x4F1520, 0x4AE890, 0x4FDC04/0x4FD534, 0x4F0564/0x4EF594, 0x4F8EE4, 0x4F5C54, 0x4F9774, 0x4F2B6C, 0x4EEF78, 0x4F1F24 | **untraced controllers**: screens render statically and navigate by the recovered graph only; lists are empty (SEASMENU: CUP1/CUP2/LEG1/LEG2 set 0x6796C4 = 0..3 then Game_setMode — known, not wired) |
| TMMENU, TMSTART, TMFORMA, TMSTRATG, TMPOSITN, TMKICKRS, TMTRANFR, PLYREDIT, TEAMEDIT | 0x48E4B4, 0x490D0C, 0x49012C, 0x490980, 0x48F8C4, 0x48F054, 0x4EE12C, 0x4F4E7C, 0x4F437C | **untraced controllers** (transfer rules are implemented in gameplay, see GAME_MODES.md) |
| LOADGAME, SAVEGAME, LOADHIGH, CREDITS, DEBUGGER | 0x4FC964, 0x4FD0A4, 0x4FE2D4, 0x4FE7D8, 0x4FF138 | **untraced controllers** (native save API exists, see SAVEGAME.md) |

Exe data used at run time comes only from committed generated tables: `ui/src/exe_tables.inc`,
`ui/src/exe_screen_graph.cpp`, `gameplay/src/exe_tables.inc` (generator `reverse/gameplay/exe_tables.py`).
