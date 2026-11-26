# Front end (interactive screens)

Code: `ui/src/frontend.cpp` (runtime), `ui/src/screens/*.cpp` (controllers, one per exe handler registered
by `0x485F34(name, handler)`), `gameplay/` (state), `app/frontend.cpp` (`fifa99 --scene frontend`).
Tests: `tests/test_frontend_flow.cpp`, `tests/test_frontend_gameplay.cpp`, `tests/test_frontend_season.cpp`
(league season / custom league with play hand-off / custom cup / Dream League to the end),
`tests/test_frontend_teamsave.cpp` (transfers, SAVEGAME/LOADGAME, original save export/import, RefPack round trip)
(`tests/frontend.cmake`). Scripted screenshots: `/mnt/2nd4TB/FIFA99/generated/frontend/shots/`.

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
| TITLE | 0x4FA180 | exact (PRES blink 1.0/0.5 s, any button → matchsel, 30 s → demo) ; demo teams 0x4AE548 not ported (defaults used) |
| MATCHSEL | 0x4EBD74 | exact: 12 icons + icon bar, modes per icon, 300 s idle → attract, quit dialog FCLG 0x11C; busy-loader disabling of MLBN/HLBN/IC07 (0x459B84(0xC)) not applicable |
| FTEAM / GTEAM / TTEAM | 0x4ED9C8 / 0x4EDC88 / 0x4EDF34 | partial: league lists (14 ids 0x586424, per-language order 0x48DC58), team lists (FCDB league order, name fitting full/short/abbr 0x51F564), defaults 0x4AE39C, forward/back exact; flags, rating bars (0x48D6B4), kits, golden-goal target and training drill selection untraced; IC05 save-default-teams dialog not wired |
| FSTADIUM/ESTADIUM/GSTADIUM/SSTADIUM | 0x4EC580 | partial: all six rows (half length, weather, speed, stadium 19 rows 0x58E04C, difficulty, day/night) write the per-match block 0x632FB1 exactly; stadium name shown; value icons (shape sets) and PICT picture not drawn |
| FCONTROL/… | 0x465E48 | partial: local device sides only (network/8-machine model untraced); IC03 → mode loading screen |
| FLOAD/ELOAD/… | 0x4ED4BC | partial: first SM_TICK requests the match, then `matchFinished` (see runtime) |
| MLTIPLYR | 0x4FBA58 | shown, connection buttons disabled: network play out of scope |
| FOPTION | 0x491F28 | exact rows/labels/values for MACH/GAME/ADVD (row table 0x493428, painters 0x49294C..), arrows 0x493088/0x493130, sliders, commit/discard/defaults dialogs; IC05 saves options.sav; in-game / network-client row hiding not applicable |
| MESSAGE | 0x487D44 | partial (see runtime) |
| (engine) | 0x4AA5C0 … | competition engine exact and oracle-verified (GAME_MODES.md); `ingestResult` feeds human matches (0x52E600/0x4A9E10/0x52E3DC). |
| SEASMENU | 0x4F5904 | exact: CUP1 → mode 10 SPFTEAM (European cups), CUP2 → mode 8 SCPCREAT, LEG1 → mode 11 SPFTEAM (12 national leagues, type table 0x4F3AC0), LEG2 → mode 9 SLECREAT |
| SLECREAT / SCPCREAT | 0x4F81E0 / 0x4F6344 | partial: defaults 0x4F61E0 and setup fields exact, commit 0x4F7E50; the dependent-list fix-ups (0x4F7378/0x4F7210/0x4F729C/0x4F7338/0x4F725C/0x4F8084) are reduced to rebuilding every list with clamping |
| STEAM / SPFTEAM / ETEAM | 0x4F3128 / 0x4F3B48 / 0x4F2B6C | partial: team picker module (0x526xxx), BTN human/CPU toggles, CPUS (FCLG 0x121), routing exact (SPFTEAM mode 10 bracket rule with the 8 team ids). Picker button shape sets not modelled (human/CPU shown by name colour); league team lists sorted by id; draws use std::mt19937 seeded from `game.seed` instead of the match RNG 0x466FD0 |
| EGROUP / SCGROUP / SCPBRACK | 0x4EEF78 / 0x4F9774 / 0x4F8EE4 | exact routing: RND1 RANDOMISE 0x4ABB24 (refused at 100, FCLG 0xA16), SCGROUP → SCUPSTND, SCPBRACK → SCPKNOC (0x4F970C), back → STEAM/SPFTEAM |
| standings S*/E* (SLEASTND, SCUPSTND, SFLESTND, SCPFSTND, ESTAND, EFINSTND) | 0x4F1520 | exact state 0x6796B8 and forward/back routing, IC10/11/12/13/05/08; rating bars 0x48D6B4 **untraced** |
| SFIXTURE / EFIXTURE | 0x4AE890 | partial: all fixtures in date order (paging 0x4AB290/0x4AB2A4 not modelled), SIMU dialog FCLG 0x11F + result message, forward 0x4AF1C0 exact; next-match header simplified |
| results / charts (S/E) | 0x4FDC04, 0x4FD534 / 0x4F0564, 0x4EF594 | partial: content from the engine accessors; layout details simplified |
| SCPKNOC/SCPFKNOC, EFSTPLAY/ESTDPLAY | 0x4F5C54 / 0x4F1F24 | partial: knockout lists and routing; AREA bracket drawing (type 17) **untraced**; trophy cut-scene → MATCHSEL |
| TMMENU | 0x48E4B4 | partial: screen table 0x58654C (TRAN → tmtranfr, KICK → tmkickrs, IGMS → tmforma (tab 0x66C748 = 0), STRT → tmstart), league/team lists; IC05 tmmng save, IC14, RSTA/RSTT reset dialogs **untraced** |
| TMTRANFR | 0x4EE12C | partial: two league/team/squad panels, bankrolls, checks 0x52D084 with FCLG 0xA0D/0xA03/0xA21/0xA0A/0xA0E, perform 0x52CFE4. The exe's drag-and-drop (0x4EE910/0x4EEA14) is replaced by select-a-player → same confirm; position column "%c." blank |
| TMSTART, TMFORMA, TMSTRATG, TMPOSITN, TMKICKRS | 0x490D0C, 0x49012C, 0x490980, 0x48F8C4, 0x48F054 | **partial: squad listing + exits only** — tmmng.db line-up/formation/strategy/kick-taker storage untraced, nothing editable; IGM presets not fed to the sim |
| PLYREDIT / TEAMEDIT | 0x4F4E7C / 0x4F437C | **exit only** (→ MATCHSEL); cusplyr/custom packers untraced |
| LOADGAME / SAVEGAME | 0x4FC964 / 0x4FD0A4 | partial: 100 native slots (TEAM list, "Empty" FCLG 0x321), overwrite 0x66F, "Game Saved" 0x414 / errors 0x32F/0x32E, load route 0x4FCDF4 exact; right column (header "home v away") blank |
| LOADHIGH | 0x4FE2D4 | exit only: highlight saving not implemented, list empty |
| CREDITS, DEBUGGER | 0x4FE7D8, 0x4FF138 | **untraced controllers** |

Exe data used at run time comes only from committed generated tables: `ui/src/exe_tables.inc`,
`ui/src/exe_screen_graph.cpp`, `gameplay/src/exe_tables.inc` (generator `reverse/gameplay/exe_tables.py`).
