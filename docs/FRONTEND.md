# Front end (interactive screens)

Code: `ui/src/frontend.cpp` (runtime), `ui/src/screens/*.cpp` (controllers, one per exe handler registered
by `0x485F34(name, handler)`), `gameplay/` (state), `app/frontend.cpp` (`fifa99 --scene frontend`).
Tests: `tests/test_frontend_flow.cpp`, `tests/test_frontend_gameplay.cpp`, `tests/test_frontend_season.cpp`
(league season / custom league with play hand-off / custom cup / Dream League to the end),
`tests/test_frontend_teamsave.cpp` (transfers, team-management edits, SAVEGAME/LOADGAME, original save export/import with
all four user tables, user\*.db files, RefPack round trip), `tests/test_frontend_audio.cpp` (jukebox / menu sounds), `tests/test_frontend_tactics.cpp` (tactics block 0x52168C,
validator/packer 0x5230D0/0x523460 and the TM line edit 0x525A80 against unicorn oracle dumps
`reverse/gameplay/oracle/otactics.py` / `otm.py`, asserted as hashes) (`tests/frontend.cmake`; ctest takes
`F99_GAME_DIR` from the cache or the environment at configure time). Scripted screenshots: `/mnt/2nd4TB/FIFA99/generated/frontend/shots/`.

## Runtime (exact unless noted)

- Layout `Message` lines are executed as the exe's object dispatcher does (grammar 0x488104): an object receiving
  `trigger` with matching key mask and input mode (8th field: 0/1, anything else = any) sends `send` to
  the target (`0` = screen handler, `this`, object name, `GRPn` = group's last hilited member). Object ops
  implemented: OM_HILITE/SHOW/HIDE/ENABLE/DISABLE/SWITCHMODE/BUTTON_UP/BUTTON_DOWN, OMLIST_CUR*/LINE*, OMSBAR_*
  to lists and brackets, OMPICT_SETSHAPENO, OMTEXT_SETTEXTID, OMCHECK_SETSTATUS, OMSLIDE_INCREASE/DECREASE; 9th
  field plays the FESFX.
- Screen handlers get `ScreenMsg{SM_*, sender, key, param1, param2}`; unhandled SM_GOTO_SCREEN follows the
  recovered exe edge (`exeScreenGraph`). Every input also reaches the screen as SM_BUTTON_DOWN/UP.
- Runtime text ids (OMTEXT_SETTEXTID / OMBUT_SETTEXTID) are FCLG string indices (0x45C374), unlike layout `TEXTID`.
- Lists (type 4): FORMAT columns (`w` width, `x` offset, `a[lcr]`, `c` colour, `{...%s...}`), NUMCOLUMNS x NUMLINES
  window; each `%s` / `%o` of a column takes the item's next ';' field, a column without one ("{}", e.g. the
  TMSTART / TMPOSITN / TMKICKRS VIS formats) takes none (item parse 0x513C90); `%o` columns name objects placed by
  screen code and draw no text. NUMITEMSH > 1 lists are grids: item (row r, column c) = scroll row × NUMITEMSH +
  scroll column + c (0x512F88 / 0x512FE0; words +0x6E4 count, +0x6EA NUMITEMSH, +0x6EC NUMITEMSV (ctor default
  0x80, 0x51192D), +0x6EE row height, +0x6F0 item width, +0x6F2 NUMCOLUMNS, +0x6F4 NUMLINES, +0x6F6 cursor; float
  scroll +0x6FC / +0x700 in pixels, `ListModel::top` + `subX` / `subY`; +0x8C bit 0 NUMITEMSV > 1, bit 1
  NUMITEMSH > 1, bit 2 WRAPROUND). Drawing (0x512FE0): NUMCOLUMNS (+1 with bit 1) × NUMLINES (+1 with bit 0) items
  shifted by the scroll remainders, each clipped to the clip rect (0x489974: CLIPRECT x0,y0,x1,y1 from the generic
  key 0x4885D9, default 0,0,WIDTH,HEIGHT from 0x4884FE / 0x48852D; `DrawText::clip`); the first index past the
  count ends drawing, with WRAPROUND it draws item 0. OMLIST_RESETITEMS (0x513EB4) drops the items only; scroll and
  cursor stay, the cursor clamped to the count when read (0x511A60 via GETSELECTED 0x512C2F; `Screen::list`).
  Ops (jump table 0x5121C4, `FrontEnd::listOp`): LINEUP / SCROLLUP 0x5140E0 and LINEDOWN / SCROLLDOWN 0x514254 by
  ITEMHEIGHT with bit 0 (refused at 0 / rows - NUMLINES rows, WRAPROUND to the last row / 0), else ±2 px within 0 ..
  rows × ITEMHEIGHT - HEIGHT; SCROLLRIGHT 0x5144F4 / SCROLLLEFT 0x514738 by ITEMWIDTH with bit 1 (limit
  (min(count, NUMITEMSH) - NUMCOLUMNS) columns, WRAPROUND to the other end) else ±8 px (limit NUMITEMSH ×
  ITEMWIDTH - WIDTH), then clamp 0x513F78; PIXELSCROLL* 0x7C..0x7F always the pixel path; PAGEUP 0x5148E0 /
  PAGEDOWN 0x514A08 only when count > NUMLINES, NUMLINES rows, clamp 0x51403C, the cursor pulled to the window's
  last / first row index (compared with the item index as the exe does), clamped; PAGERIGHT 0x514BA0 / PAGELEFT
  0x514D08 NUMCOLUMNS columns with bit 1 (else ITEMWIDTH / 3 px); CURDOWN 0x51500C / CURUP 0x514E2C NUMITEMSH items
  (bit 0 clear: the pixel scroll), past the end WRAPROUND to item 0 / the last item else refused, the cursor's row
  brought into view by SETPOSV; CURRIGHT 0x5151EC / CURLEFT 0x515444 within the cursor's row (row length min(count
  - row start, NUMITEMSH), first item cursor - cursor % row length as computed there), by SETPOSH. A refused step
  plays FESFX_END at priority 2 (0x45B57C is constant 1; 0x45B584 only clears the never-read 0x65F9F0), a step
  FESFX_SCROLL. LINE / SCROLL / CUR ops then set the repeat delay to AUTOREPEATRATE when given (+0x794, ctor -1,
  0x45B574). SETPOSV / SETPOSH (0x513EF8 / 0x513F38) store pixels, then clamp 0x51403C (y < 0 → 0; y + NUMLINES rows
  past the rows → rows - NUMLINES rows, may be negative) / 0x513F78 (x < 0 → 0; x + NUMCOLUMNS columns past
  min(count, NUMITEMSH) columns → that minus NUMCOLUMNS, not below 0). TELL answers (0x5129BC..0x512AB1): width
  min(items, NUMITEMSH) × item width, height rows × row height, windows NUMCOLUMNS / NUMLINES items while bit 1 /
  bit 0 (else WIDTH / HEIGHT), positions = the pixel scroll.
  Item colours (0x51320B; keys 0x511BD5..0x511C53, ctor defaults 0x511981 = 0/1/2/3): the focused list's
  cursor item HILITEDTEXTCOLOURID, item status 2 DEPRESSED, status 4 DISABLED (OMLIST_SETITEMSTATUS 0x84, e.g.
  0x4919C0 / 0x4915C4), else NORMAL. The pointer over a visible item of the hilited list moves its cursor (OM_TICK
  0x5124A1 → 0x5138F0, FESFX_CURSOR priority 2 when the row changes, static 0x67C798), also right before a press;
  presses on a status-4 cursor item play FESFX_ABORT and are swallowed (0x51217C). OM_SWITCHMODE has no list case
  (0x5121C4 entry 0x3C → 0x512F07, the generic input-mode toggle 0x488FD0).
- Held buttons (FE loop 0x45B860..0x45C182; timer 0x65F9BC, delay 0x65F9D4 = 6 at 0x45B3DC): a press made while
  nothing is held sends SM/OM_BUTTON_DOWN with the next event due at clock + delay + 10; its UP comes on release or
  once due (next due clock + delay, + 0x14 the first time); a held direction (FEJ_UP/DOWN/LEFT/RIGHT) then repeats
  DOWN when due with UP the next frame and resets the delay to 6. The app passes physical keys with
  `keyboardKey(…, hold = true)` / `keyboardKeyUp` and drops OS repeats; `FrontEnd::key` (scripts, tests) sends the
  pair at once. Shortcut: character key words send DOWN / UP at once (the exe sends the UP on release, 0x45BDAD).
- Scroll bars (type 6, ctor 0x51831C, props 0x5181B8..0x5182C2): DIRECTION (default 1 vertical), track from 6 px
  over DIMBAR - 12 px, thumb DIMTHUMB long; TARGETID lines (one target each, +0x144, count +0x164). The tick
  (0x5189D8) asks the first target OMSBAR_TELLHEIGHT/TELLWINHEIGHT/TELLPOSY (horizontal: WIDTH/WINWIDTH/POSX),
  content below the window counting as the window, and puts the thumb at start + pos × (track - thumb) /
  (content - window) (0x518DAA; nothing to scroll leaves it at the start [INFERENCE], the exe divides 0 by 0).
  Region bits +0x166 (0x518DFC, pointer over the bar: arrow 0 1, arrow 1 2, thumb 4, track before 8, after 16;
  first hit). OM_BUTTON_DOWN (0x51946C, only while the content exceeds the window) plays FESFX_SCROLL when an arrow
  or track bit is set, ORs key bits (vertical FEJ_UP 1 / FEJ_DOWN 2, horizontal FEJ_LEFT 1 / FEJ_RIGHT 2) and with
  the thumb bit starts the drag; OM_BUTTON_UP (0x519554) sends by priority 8, 16, 1, 2, 4 PAGEUP / PAGEDOWN /
  SCROLLUP / SCROLLDOWN / ADJUSTPOSITION (horizontal PAGELEFT / PAGERIGHT / SCROLLLEFT / SCROLLRIGHT /
  ADJUSTPOSITION) to every target, so a held key repeats through the button repeat; OM_UNHILITE (0x519430) clears
  the bits. Dragging the thumb (0x518FF7) moves it within the track and sends SETPOSV / SETPOSH = (thumb - start) /
  (track - thumb) × (content - window) (0x519250 / 0x5193F3).
- MESSAGE pop-up (0x487710 / 0x487D44): text word-wrapped at 260 px into at most three lines (the third keeps the
  rest), placed by 0x487BF8 on LIN2 (one), LIN4/LIN5 (two) or LIN1..LIN3 (three); BTN1/BTN2 return 0/1 via
  SM_DIALOG_RETURN. Button set = the caller's EBX (0x66C2A0; jump table 0x487B70 in 0x487B8C): 0/3 BTN1, 1/5 and
  above 6 both, 2/4 BTN2 (OM_SHOW 0x35 / OM_HIDE 0x36); sets 2/4/7/8 hilite BTN2 by default (0x66C29C → 0x487E94);
  set 6 shows no button and returns 2 once the FE clock passes now + ECX (0x487CBF / 0x487D6E). Every ported call
  site uses 0 (OK) or 1 (Yes/No) like the exe; set 6 only appears on the network screens.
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
- Mouse is primary (hover hilites, press/release = OM_BUTTON_DOWN/UP + FEJ_MOUSEL). Keyboard (`ui::keyboardInput`,
  `FrontEnd::keyboardKey`, app maps SDL scan codes to PC set-1 codes): WM_KEYDOWN 0x495570 sets 0x57F608[scancode]
  (remap 0x586834) and queues {scancode, char} in the ring 0x66CC40 (0x494D40); Input_readKeyboard 0x42E2D0 fills the
  device record: +0 key word popped by 0x497B20 (0x497A30: table by Alt 0x57F640 > Ctrl 0x57F625 > Shift
  0x57F632/0x57F63E > Caps 0x57F604 (toggled by scan 0x3A) > normal = 0x57F7F4 / 0x57F799 / 0x57F6E3 / 0x57F73E /
  0x57F688; byte < 0x80 = character, 0x80..0x8F → v << 8, ≥ 0x90 → (v & 0x7F) << 8: arrows 0x4800/0x5000/0x4B00/0x4D00,
  Enter 0x0D, Esc 0x1B, Backspace 8), +0xA d-pad nibble (0x57E188: ↑1 ↓2 →4 ←8) and buttons << 4 (0x57E130: A S D Q W
  E = 1 2 4 8 0x10 0x20, LCtrl/LShift 0x40, Alt/Ins 0x80, Space 0x100). 0x45C09F copies them into the FE record
  0x65FA04: low word the key word, high word buttons (bits 0..9) and d-pad (bits 10..13), i.e. FEJ_BUTA..FEJ_SELECT
  and FEJ_UP/DOWN/RIGHT/LEFT; layout keyMasks compare the whole value (0x488B34 `cmp ebp,[msg+0xC]`, hex "0x0d" or
  FEMSG key names FEJ_CR/FEJ_ESC/FEJ_KEYL...). While the focused Edit is in input mode 1 only the key word is sent
  (typing; [INFERENCE] the exe's typing flag 0x66C198 suppresses the device bits). Hotkey indices (+2, table 0x57E030:
  F1..F10 → 2..0xB, F11/F12 → 0xC/0xD) feed SM_HOTKEY; the default 0x4870B8 (when a handler returns unhandled) jumps
  F1 MATCHSEL, F2 ETEAM, F4 FTEAM, F5 GTEAM, F6 SEASMENU, F7 TTEAM, F8 MLTIPLYR (target static 0x5832D4) — from the
  main menu at once (back = MATCHSEL), elsewhere after the FCLG 0x115 Yes/No box — gated by the network state
  (0x459B84 cmd 0xC game running, 0x4FC8E8 lobby busy: `FrontEnd::net`); F11 the hang-up box FCLG 0x2E8, F12 the
  quit box FCLG 0x11C; callback boxes use 0x66C298 (1 BTN1 / 0 BTN2 / 2 timeout). [INFERENCE] the key word is
  still delivered after SM_HOTKEY (CREDITS 0x4FE7D8 reacts to Esc, which is also hotkey 1).
- Rendering: the draw list is CPU-composited (`ui::composite`, original FFN fonts and blending) into one 640x480
  texture drawn by the SpriteBatch. Button shape sets: every FNAME line (LAY, INC, VIS order) is one set
  (0x50D930, count +0xAC, current +0xAD; OMBUT_NEXTSET 0x50E1D1 wraps at the count); screens set the current set
  with `Screen::setShapeSet` (x STADIUM value icons, picker BTNn state). Bars (type 5, 0x50D468): entry
  `v*count/MAXVALUE - 1` (v = 0 → 0; MAXVALUE default 100) drawn into a DIRECTION rect (jump table 0x50D458): 0 x,y /
  1 right-anchored / 2 bottom-anchored / 3 top, width (dir 0/1) or height (dir 2/3) = the entry's size, or
  object size·v/MAXVALUE with `SCALABLE=1` (+0x4C bit 0x40); dir 2/3 use the object width. The entry is stretched
  into the rect (0x449A80, nearest sampling [inferred]); unscaled bars with 10+ entries draw it unstretched at the
  rect origin (0x4499E4). Image message 0x57 (shape by tag, 0x51753C) and 0x4F (palette entry recolour, 0x517868)
  are modelled for paletted shapes. 8-bit shapes with a 0x2A palette (colour × alpha art) use the exe's software
  blender 0x4B5580 over the 0x45E450 palette: dst·(255−A)>>8 + RGB, nothing below A 0x10, copy from A 0xFC (see
  docs/VISUAL_REGRESSION.md for the fit; the FE draw 0x4499E4 picks 0x4B56B0 for objects with +0x4C bit 0x80 =
  ALPHABLEND / TRANSPARENT_50_PLUS_50, 0x48872A, else the convert-and-copy blitter 0x4611C0 → 0x500010 with the
  copy table 0x580CDC). Hilites.fsh vs Ehilite.fsh (resolved, static RE): the draw state 0x57F33C takes the
  object's +0x4C flags (0x449C88); 0x4499E4 picks 0x4B56B0 for bit 0x80, the TRANSPARENT blitter 0x461970 for bit 0x8,
  else 0x4611C0. Constructors default +0x4C to 9 (bit 0x8) — buttons (type 2, 0x50E7F6), pictures and most classes;
  only type 3 (0x5162AE) and type 21 (0x51DCDC) use 0x89 outside the game (0x45C224 == 0); the ALPHABLEND /
  TRANSPARENT_50_PLUS_50 keys set bit 0x80 (0x48874A / 0x48878E). FCONTROL HLnn (type 0) and FOPTION MHnn (type 2,
  Ehilite) carry no blend keys, so both take the same path 0x461970 → 0x4618A0 (8-bit on a 16-bit surface: key copy
  0x5038E0, index 0xFF transparent; else 0x500010 / table 0x580CEC) and the exe draws them identically. The
  per-file fit difference therefore comes from the capture pipeline (the retail D3D driver alpha-blends every
  textured draw, D3DA.DLL 0x60004358), not from a per-object rule; the port keeps one rule per palette type.
- Scripted input: `fifa99 --scene frontend --fe-start SCREEN --fe-script 'click:FRBN;wait:30;shot:a.png' --screenshot out.png`
  (steps click/move/clickxy/key/wait/goto/shot; 20 ms per frame).
- Audio (`app/frontend_audio.cpp`, windowed app; `tests/test_frontend_audio.cpp`): menu sounds and the music jukebox
  on an f99_audio Mixer with the default output device.
  - FESFX n (the 9th Message field) plays GAME00.BNK patch 80+n (table 0x587938, bank slot 0 0x433D2C, player
    0x4AE0A8 → 0x433B90) at MenuSfxVolume (vol·127/100). One sound per frame (0x4AE054): message sounds queue
    with priority 1 (0x488BF6); OM_HILITE → FESFX_CURSOR priority 0 (0x489398); OM_BUTTON_DOWN with
    FEJ_BUTC/FEJ_MOUSEL → the object's default sound priority 0 (0x4894F8/0x489568: class default 2 for
    button/animbutton/checkbox/list, `SFX` key overrides, button IC## → 3 except IC01/02/04/14/17/18 → 0, 0x50DE62).
    Object sounds need a visible, enabled object of a class with ctor flag 0x2000 and its `Sound` mask (0x48892C).
    Higher-or-equal priority replaces the queued id; the end of the frame plays ids 0..6 and resets. Repeat guard
    (0x433BA8): the same patch within 20 ticks of timer 0x65FAA4 (100 Hz, 0x45D510(100) from 0x435A95) = 200 ms is
    dropped; volume ≤ 0 plays nothing.
  - Music: up to 10 DATA/AUDIO/MUSC/*.ASF in directory order (0x4335E4, "%s\\*.asf"), shuffled rounds with rand
    0x49715C (seeded with the input-RNG seed << 25 by 0x466FA0 → 0x4971C2; oracle-checked), a round never starts
    with the last track (0x433794; the first round never starts with track 0), next track when one ends
    (0x433820). Hook 2 (0x4ADFAC → 0x4338F8(500): fade out, stop) on LEGALSCR init 0x4FA112, video start 0x4FA087
    and the loading screens 0x4ED4CD; hook 1 (0x4ADF98 → 0x433974(0x257, 100)) before TITLE (0x4F9E30); FE loop
    entry 0x43AD46 (0x433974(0x2BC, 100)) at start and after every match. Volume: 0x4354D0(4, 100) =
    100·vol[4]·127/10000 with vol[4] = MusicVolume (options +0x1A: 0x44E5A4 kind 1 → 0x43AF80 sets channels 4 and 5).
- Match hand-off: `takeMatchRequest()` yields `gameplay::MatchSetup` (0x52D530: squads with the cusplyr.db overrides
  and the 0x52168C tactics block in `TeamSheet::tactics` with DB player ids, +2 = 0, converted in the match by
  0x49E970; competition modes set `competitionFixture`
  and call `beforeUserMatch`); `app/frontend.cpp` plays it (docs/MATCH_PLAY.md), folds the result back with
  `gameplay::ingestResult` and calls `FrontEnd::matchFinished(played)`, which resumes on the mode's table screen
  (Dream League ESTAND, leagues SLEASTND, cups SCUPSTND/SCPKNOC) or MATCHSEL (the exe's post-match return screen
  itself is not traced; `matchFinished` is that reduction).
- Trophy presentation (`Competition::trophyCheck`, traced): EFIXTURE/SFIXTURE (0x4AE890) clear the state 0x66F916 at
  SM_INIT (0x4AE8BD) and set it to 1 at SM_PURGE (0x4AEA37); the seasons' table forward in state 1 sets it to 1 too
  unless 3 (0x4F1897; the Dream League calls straight on, 0x4F1808), as do the final screens SCPFKNOC / EFSTPLAY on
  forward / IC03 (current name ≠ scpknoc / estdplay, 0x4F5DA4 / 0x4F20FB). 0x4AF920 → 0x4AF7C0: state 1 or 2, mode
  8..11 or 3 and the competition finished (0x4AA7C8) → play every remaining round (0x4AB638), champion / runner-up
  = rows 0 / 1 of the sorted final table (0x4AAE38 / 0x4AAE98; stage kind +0x34E 2: table by format code +0x350
  0x3A..0x3E → phase 0/2/6/14/30 (0x4AAF0C), 4: phase 0; other kinds read the caller's EBX — undefined, here no
  team). A human champion → state 2, side 0; else in cups 8 / 10 / Dream League with structure kind 1 a human
  runner-up → side 1. State 2 → 0x4AAAA8: 0x65EF34 = kind 4 ? 1 : 8 (0x52E3C0), mode / kind via 0x52E280, stage
  kind = 7, type = 0x17, +0x114E8 = side, +0x114E6 = team, the team's squad loses flags / suspensions / injuries
  (0x4AAB07, records without goals or cards are not rewritten) → EFLOAD (mode 3) / SFLOAD; else MATCHSEL. The load
  screen's match has the trophy team on both sides (0x52DC2F), presentation mode 0x65EF00 = 1 and result 0x65EF04
  = 2 (champion) / 0 (runner-up) (0x52DB27..0x52E0D3), no fixture; afterwards MATCHSEL. The 0x52E154 competition
  class 0x65EF2C is not a sim input in the port. End to end: the load screen paints the trophy team (0x4ED560, state
  2 → 3) and `test_matchplay` (trophyMatch) runs a type 0x17 setup from a real finished league through `MatchPlay`
  to its end (presentation 1 / result 2; ~700 ticks).

## Screens

| Screen | Handler | Status |
|---|---|---|
| LEGALSCR | 0x4FA0C0 | exact (5 s, then video 0) |
| FEVIDEO | 0x4F9EE0 | exact: sequencing (0x4F9E44: ealogo → intropc → title; club intros → mode loading screen) with the music hooks above; jump table 0x4F9EAC: INIT plays the VIDE object, TICK status 0 → next, BUTTON_DOWN swallowed, BUTTON_UP stops and ends. Video object class 0x4AFA44 (ctor 0x4AFB54, keys VIDEO id +0x9C / REPEAT +0xA0; 0xCF play 0x43D944, 0xD0 stop 0x43DB68, 0xD1 status +0xA4, 0x2A update 0x43DBD0, 0x33/0x34 hide/show) in `ui/src/video.cpp`: file table 0x57EC90 (24 ids), MAD frames via `formats::MadVideoDecoder`, frame time from the key-frame header +0xC (16.16 ms), scale mode table 0x57ECF0 fixed at row 3 (2× with interpolation, 0x52EF6E/0x52EFCA; the exe picks the row from a 32-bit CPU-clock count 0x587324 that wraps on modern CPUs), centred at (320 − w, 240 − h) except id 23 (object position), end = max(frames·step, audio length), loops on REPEAT or id 23. SCHl audio streams through `AudioSink::videoAudio` at gain 1.0 [inferred: 0x4B0FB0 → 0x49E2FC has no volume argument]. Timing follows the FE tick, not the exe's audio-clock correction (0x43E120) |
| TITLE | 0x4FA180 | exact (PRES blink 1.0/0.5 s, any button → matchsel, 30 s → demo with teams 0x4AE548 and one-off competition 0x4AE6C4) |
| MATCHSEL | 0x4EBD74 | exact: 12 icons + icon bar, modes per icon, 300 s idle → attract, quit dialog FCLG 0x11C; busy-loader disabling of MLBN/HLBN/IC07 (0x459B84(0xC)) not applicable |
| FTEAM / GTEAM / TTEAM | 0x4ED9C8 / 0x4EDC88 / 0x4EDF34 | partial: league lists (14 ids 0x586424, per-language order 0x48DC58), team lists sorted by 0x4A9588 (full name, first letter folded by 0x5876A4), name fitting 0x51F564, defaults 0x4AE39C, forward/back exact; big flags LEG1/LEG2 (0x4AE660 → 0x48DD34, table 0x586504), team swatch FLG1/FLG2 (0x51F8B5: national "%04d", clubs "0000" recoloured with kit colours 0x48D9D0 / palette 0x5863BC), rating bars (0x4AE240 → 0x48D6B4 from the 0x4ABD90 squad averages +0x4A..+0x4E, with the cusplyr.db overrides of 0x5202B0 via `gameplay::playerRecord`; custom.db kits/names/bankroll folded into `Game::data` by `syncRosters`); IC05 (FTEAM/GTEAM only, 0x4EDBC8/0x4EDE8C): "Set Teams as Default" FCLG 0x890 → yes commits both sides (0x4AE2E4) and 0x521344(4) → Options_saveDefaults 0x43B4C8 writes user\default.sav (u16 league id + u16 team id per side, 'FIFA' at +8; `gameplay::saveDefaultTeams`), read back after Options_load by 0x43B2A0 (`loadDefaultTeams`); result box FCLG 0x1F9/0x1A/0x32D. The golden-goal target and the training objectives are not front-end choices: they are the in-match pause screens PMGOLD (handler 0x4280C4: 0x57D74C, default 1 at 0x4280DD, copied to the sim's 0x65EEF0 at 0x428137/0x4281DB) and PMOBJEC1/PMOBJEC2 (0x428464), wired in-match (docs/MATCH_PLAY.md "Pause screens") |
| FSTADIUM/ESTADIUM/GSTADIUM/SSTADIUM | 0x4EC580 | partial: all six rows (half length, weather, speed, stadium 19 rows 0x58E04C, difficulty, day/night) write the per-match block 0x632FB1 exactly; default stadium = home team's +0x71 (0x48D630/0x4EC637); STAD name, PICT P001+row (0x4ECFA0), NEXT "home v away" (0x4ED010, FCLG 0xA3F); value icons = button shape set per value (0x4ECF58) |
| FCONTROL/… | 0x465E48 | partial: local device sides only (network/8-machine model untraced); CN<side><row> icons (KEYB device 0 / GPAD) and HL highlights shown only for assigned slots, TMM1..4 hidden off-network (0x465D7C / 0x4659BC / 0x465C94); TM01/TM02 = team full name of the side (fixture in Dream League / seasons, 0x4AAD78) or Training FCLG 0x132 "Attack" / 0x2CD "Defence" (0x465AE8, table 0x4657A0); FLG1/FLG2 hidden in Training (0x46611F), else set by 0x48DA50 (objects 0x58641C: league 0x2D → crest "%04d", clubs "0000" + palette 2/1/0 from 0x48D9D0, i.e. the FTEAM swatch; FLG2 hidden when 0x66F916 == 2 — competition flag, not reachable from FCONTROL's local modes [INFERENCE]); IC03 → mode loading screen |
| FLOAD/ELOAD/… | 0x4ED4BC | exact: SM_INIT music fade (0x4ED4CD) and the painter 0x4ED560 — teams: reel (0x679920) / demo 0x48D69C, friendly / golden goal the team widgets 0x48D604, training home only, trophy (0x66F916 == 2, set to 3 by 0x4AF7AC so the trophy is not offered again) the trophy team 0x4AF7B4 only, else the current fixture 0x4AAD78; per side T<n>TX = team name, and for the formation-record-0 slots in order 0x58E128 that are used (+0x12) with a player record (0x5202B0) TMT<n> += name (+0x28) and P<n>TX += FCLG 0x58E0E4[slot]; FLG1/FLG2 by 0x48DA50 (FLG2 hidden in a trophy match, 0x48DB83). The first SM_TICK requests the match, then `matchFinished` (see runtime). SM_INIT also hides a CHAT object (0x4873A4), which no loading layout has |
| MLTIPLYR | 0x4FBA58 | done: connection type table 0x58E31C, refresh 0x4FABF8, network widgets 0x4FAEC8, game list 0x4FB3C4 / machine list 0x4FB598 (net `Browser`: LAN broadcast + direct `--net-join`), INIT/JOIN, chat CHT1 (draw 0x51E1A8), lobby events 0x4FB8B0 (0x20000 start → MATCHSEL, 0x30000\|m eject 0x11B/0xA12), IC01 0x11C / IC02 0x121 / IC03 start, mltset.dat (COM byte +0x67) and mltdir.dat SAVE/DELE (0x2E3); the host's kick-off becomes the lockstep Start (docs/NETWORK_PROTOCOL.md); ctest `net_frontend_two_process`. Serial and modem are unsupported: no serial null-modem or TAPI modem link exists to drive, so the serial box ends with the exe's failure 0x333 and the modem list is empty (DIAL/WAIT disabled, as the exe does with 0 TAPI devices); the phone directory's in-place row editing goes with the modem |
| FOPTION | 0x491F28 | exact rows/labels/values for MACH/GAME/ADVD (row table 0x493428, painters 0x49294C..), arrows 0x493088/0x493130, sliders, commit/discard/defaults dialogs; IC05 saves options.sav; in-game / network-client row hiding not applicable |
| MESSAGE | 0x487D44 | exact (see runtime), including the callback mode 0x66C298 (set by 0x487D3C): with a callback the box pops and calls it with 1 (BTN1, 0x487DDB), 0 (BTN2, 0x487E0C) or 2 (set-6 timeout, 0x487D9F) instead of sending SM_DIALOG_RETURN (`FrontEnd::messageBox` onClose). Callers: hotkey boxes 0x487334 (F1..F8 target, FCLG 0x115), 0x48730C (quit FCLG 0x11C), the 0x477F88(8) network hang-up box (FCLG 0x2E8), and the MLTIPLYR link boxes 0x4FAB48 / 0x4FAB08 / 0x4FAAFC (WAIT/DIAL FCLG 0x9DD, 0x222) |
| (engine) | 0x4AA5C0 … | competition engine exact and oracle-verified (GAME_MODES.md); `ingestResult` feeds human matches (0x52E600/0x4A9E10/0x52E3DC). |
| SEASMENU | 0x4F5904 | exact: CUP1 → mode 10 SPFTEAM (European cups), CUP2 → mode 8 SCPCREAT, LEG1 → mode 11 SPFTEAM (12 national leagues, type table 0x4F3AC0), LEG2 → mode 9 SLECREAT |
| SLECREAT / SCPCREAT | 0x4F81E0 / 0x4F6344 | exact: defaults 0x4F61E0, setup fields, commit 0x4F7E50 (name from CPNM / LS10). SCPCREAT selection dispatch per sender (0x4F63A6): dependent-list rebuild 0x4F7668 for LST3/LST4/LST6/LST7 (jump tables 0x4F7634/0x4F7648/0x4F7658), per-type row counts 0x4F7378, group row enables 0x4F8084, focus skip 0x4F729C (KO-only static 0x6798EC); SLECREAT: only AR03/AR04/LST2 run the legs fix-up 0x4F8CC4 (persistent static 0x58E2CC, an exe quirk kept). IC01 quit box (FCLG 0x11C, dialog 100), IC04 main-menu box 0x4876A0 (FCLG 0x115, yes → MATCHSEL; no hides IL01..IL04) |
| STEAM / SPFTEAM / ETEAM | 0x4F3128 / 0x4F3B48 / 0x4F2B6C | exact: team picker module (0x526xxx), BTN human/CPU toggles (0x5264F4), CPUS (FCLG 0x121), routing exact (SPFTEAM mode 10 bracket rule with the 8 team ids). Rows 0x526130: TXnn name "%s", FLGn national crest "%04d" (0x488DB8) or club "0000" with palette entries 2/1/0 = kit colours (0x48D9D0), BTNn shape set = row state (msg 0x62 → 0x50E26B; the lock 0x66/0x67 on full selections only blocks user set cycling). ETEAM only (callers 0x4F2BB4 init row 0, 0x4F2C2D..0x4F2E08 highlight): rating bars ALL1..SPD1 0x526730 → 0x48D6B4 and crest BRON "%04d" + TXT2 name (0x5267C8); STEAM/SPFTEAM never set their bars (value 0 → nothing drawn). League team lists sorted by 0x4A9588 (0x5269E4); draws use the input RNG 0x466FD0 (fill-random 0x52703C, lanes, human pick 0x4F3878, one draw per SM_TICK 0x4F3347) |
| EGROUP / SCGROUP / SCPBRACK | 0x4EEF78 / 0x4F9774 / 0x4F8EE4 | exact routing: RND1 RANDOMISE 0x4ABB24 (refused at 100, FCLG 0xA16), SCGROUP → SCUPSTND, SCPBRACK → SCPKNOC (0x4F970C), back → STEAM/SPFTEAM |
| standings S*/E* (SLEASTND, SCUPSTND, SFLESTND, SCPFSTND, ESTAND, EFINSTND) | 0x4F1520 | exact state 0x6796B8 and forward/back routing, IC10/11/12/13/05/08. No rating bars: 0x48D6B4 has only two callers (0x4AE285 team select, 0x526793 picker/ETEAM) and the standings layouts have no bar objects |
| SFIXTURE / EFIXTURE | 0x4AE890 | exact: LIST callback rows 0x4AEB70 over the date-ordered matches (0x4AB290 count / 0x4AB2A4 by date index) with the language formats (0x633047: 3 "%2d. %s;%2d.%02d", 1 "%s %2d;%2d:%02d", 0/4 "%2d %s;%2d:%02d", else "%2d %s;%2d.%02d"; human teams {c2} else {c4}, 0x4AAF6C); first-unplayed index object +0x1144E (−0x20 for type 0x11 with stage +7 == 1) made visible ±5 (0x4AF0F8); CK01..CK10 "Play" boxes (0x587984) = human bit of the visible unplayed rows (0x4AEEC0, refreshed when the list scrolls), a click sets it on the match and its linked leg (0x4AEFF0 → 0x4CA620; checkbox self-toggle 0x50EE44); NEXT = round label (FCLG 0x3A3 / 0x885 / 0x636 by round class) + weekday (0x5879AC) date + "home v away" (0x4AF3C4); SIMU dialog FCLG 0x11F + result message, forward 0x4AF1C0 |
| results / charts (S/E) | 0x4FDC04, 0x4FD534 / 0x4F0564, 0x4EF594 | exact: `Competition::resultsTable` (legs 0x4AB2DC, team count 0x4AB31C, Dream League group teams obj +0x114F8 + group × 0x14 else stage list 0x65A178, sorted by name; cells obj +0x118CC + leg × 0x12C0 + col × 0x78 + row × 3 {goals, goals, played}); SRESULTS TM01 labels / TM02 names / TM03 cells (NUMITEMSH = team count), ERESULTS TEAM rows + TM01..TM10 headers (colour 2 human), GRUP 0x3FA/0x3FB with AR03/ARO4 group toggle, IL01/IL03 hidden, IC01 quit / IC03 back. Charts: `Competition::chartPlayers` (team squad / Dream League 0xC5 teams / stage teams; quicksort 0x4A943C ascending on -goals or -(yellow + 2 × red), table-8 records only), top 20 stopping at zero, colour 2 human (LEAG 0) else 9, PLY1 "{c%d}%s" / NMBR / TEM1 / RCRD / YCRD, no-stats FCLG 0x646, TEAM list (short names in language 3), TEM2/REDD/YELO/LEAG/GLTX labels (0x93D, 0x429/0x785, 0x9FD, 0x68D/0x940, 0x429/0x1ED), EPCHART param1 check, IC04 main-menu dialog. The exe looks up 'SCOR' where the layouts name SCRO (no effect, kept) |
| SCPKNOC/SCPFKNOC, EFSTPLAY/ESTDPLAY | 0x4F5C54 / 0x4F1F24 | knockout lists and routing; the AREA bracket (objecttype 17, class proc 0x51B254) is ported: `Competition::bracket` is the data half of builder 0x51B85C (stage 0 structure kind 1 (0x4AACAC): size class [stage +0x350]-0x3A (0x4AB058), rounds 0x592B90, ties per round 0x592B96 rows, slot -> pair 0x4AB158 (0x587822..0x58785A) -> phase 0x4AB0C4 (0x5877B0..0x5877E4), drawn flag phase +0x5B (0x4AB1EC), legs +0xE, records +0x2A4 with leg 2 swapped; other kinds: 16 brackets of phases 0..15; size class 5 (64 teams) has no slot/pair table, so every slot maps to pair 0 as in the exe; champion via 0x4AB638 + 0x4AAE38 when 0x4AA7C8 and kind != 2); `Screen` draws it like 0x51C24C (ctor 0x51ACE4 defaults, INC keys via 0x51AE64, bubble BUBBLEFILE/BUBBLESHAPE (init 0x51B7E4, nothing drawn without it), columns centred on round 0, x87 truncation, cull rules, 0x4ABD90 +0x26 names in colour 2/4, `drawline` connectors in colour 0, "%2d" scores with the exe's leg colour order, champion bubble), clipped to the object (0x51C190; glyphs are not cut: strings starting outside are dropped). Scrolling exact through the TargetID scroll bars SBAR / SBR2 (see Scroll bars above): geometry of 0x51B85C — content height = column 0 height when it fits (no vertical scroll) else + bubble / 2 (0x51BC3D) with limit 0x67C7A8 = content - height, then TELLHEIGHT loses 100 for > 8 round-0 brackets (32/64 teams) or 20 for 8 (0x51BCB7); content width = columns × (bubble width + ROUNDXSPACING) + ROUNDXSPACING over the drawn rounds and the champion, limit 0x67C7AC (0x51C06A, 0 when negative); messages (0x51B2A1..): TELL 0x9C..0xA1 = content / object size / scroll, SETPOSH/SETPOSV 0xA2/0xA3 (and 0xCD/0xCE) store, SCROLLUP/DOWN/RIGHT/LEFT ± 0x14 (0x67C7B0 / 0x67C7B4, set by init 0x51B7E4) clamped to 0..limit, PAGEUP/DOWN/RIGHT/LEFT ± 100 (+0x128 / +0x124) clamped to 0 / content - size. Post-match return follows 0x4FCDF4. Trophy return path: implemented (see "Trophy presentation" above) |
| TMMENU | 0x48E4B4 | exact: screen table 0x58654C (TRAN → tmtranfr, KICK → tmkickrs, IGMS → last IGM tab 0x66C748, STRT → tmstart), league/team lists, module reload 0x48E3F4 (0x52507C) on init / team change with FELD; dialogs via 0x487710: IC05 FCLG 0x827 → 0x521344(5) → 0x43B578 (xfer.db + tmmng.db, mask 3; SM_IORESULT 0 and result box FCLG 0x1F9 / 0x1A disk full / 0x32D), RSTT 0x7A0 → delete the team's tmmng record (0x4A89A8), IC14 0x79A → clear tmmng (0x4A8F3C 0x5874F4), RSTA 0x79C → clear xfer (0x4A8F3C 0x5874C8) |
| TMTRANFR | 0x4EE12C | exact: two league/team/squad panels, bankrolls, checks 0x52D084 with FCLG 0xA0D/0xA03/0xA21/0xA0A/0xA0E, perform 0x52CFE4. Drag-and-drop exact (0x4EE910 / 0x4EEA14): LST1/LST2 OM_BUTTON_DOWN+FEJ_MOUSEL → SM_PROCESS_HIGHLIGHT grabs the cursor row (statics 0x58E170 item / 0x58E174 side, reset by SM_INIT 0x4EE896; item status 2 via 0x4915C4), the next release — the list's SM_PROCESS_SELECTION param 0 or SM_BUTTON_UP anywhere (0x4EE2C1) — offers him to the other team through the confirm 0x4EEB00 and clears the status. Rows from the row callback 0x4EE5EC: "%s%s;%s;%d" = "%c." initial (runtime +0x3A) + name, club position name (0x48F64C, table 0x48F600), value via the currency converter 0x4A68BC (16.16 factor per language byte 0x633047); BNK3/BNK4 = FCLG 0xA43 "£%s" of the converted bankroll (0x4EE684). LAT1/LAT2 (0x4EEE1C / 0x4EEE50 → 0x4914B4 EBX 1 on the team widgets 0x58E184 / 0x58E188): the 11 attribute values (slot + 1, "%d", table 0x586640) of each squad player in the NUMITEMSH 11 grid, the cursor kept on its column (GETSELECTED % NUMITEMSH set back on row 0), so ARR1/ARR2 (OMLIST_CURLEFT/CURRIGHT to ATTR, LAT1, LAT2) scroll the visible column; the SLST / SLS2 scroll bars move LST1 + LAT1 / LST2 + LAT2 together. SM_PROCESS_SELECTION acts only for BTL1..BTR4 (other senders 0x4EE16A): repaint, then when both widgets hold one team (0x4EEDB0, 0x51FCF4) 0x4EEDF0 steps that picker's team list once more — TEAM for BTL1/BTR1/BTL2/BTR2, TEA2 for BTL3..BTR4; EBX 1 = 0x7B OMLIST_CURLEFT for BTL2/BTL4, 0 = 0x7A OMLIST_CURRIGHT for BTR2/BTR4 and the league steps — and refreshes |
| TMSTART, TMFORMA, TMSTRATG, TMPOSITN, TMKICKRS | 0x490D0C, 0x49012C, 0x490980, 0x48F8C4, 0x48F054 | data exact (gameplay/tm_editor: module [0x592FB0] load 0x52507C, line edit 0x525A80 + 0x5255EC, mentality 0x4908C8/0x525FA8, swap 0x525FD8, takers 0x526094, dirty 0x5256A8, save 0x525668 → 0x523460, revert 0x52576C; tactics block 0x52168C and record layout traced, oracle-verified). Screens: IGMT/BTL2/BTR2 preset 0x48FC68, FORM/BTL1/BTR1 tabs (forma → positn → stratg), TMFORMA TXT3..8 + BAR/BTN (0x48FF3C, option labels 0x3BD/0x2DE/0x915, IGM1..3 "%d-%d-%d"), TMSTRATG BUT1/BUT2 + BAR1 shape + IGM1..3 {4,2,0,-2,-4}, TMKICKRS BARS/BRS2 ("%c." initial + name, 0x570B60 / 0x570B74) + LST1, TMSTART pick/swap rules 0x491C98 + ICON pitch/attribute toggle, forward auto-save 0x49066C (FCLG 0xA1F when tmmng.db is full) / back "Cancel Changes?" (FCLG 5) 0x490618. Team widget entries (0x54F770 mode 0): starters (+0x44 status 0, +0x40 = slot), squad players outside block +0x166 (status 1), the block's 9 (status 2), +0x40 of the others = position byte (club +0x15 / national +0x16, 0x54FA8C); +0x48 flags from 0x4A7B10 (0x54FD18): bit 0 suspended, bit 1 injured, bit 2 suspension field 7 — rows disabled for flags & 7 (0x4919C0), swaps refused for & 5 (0x491C98). Row callbacks (installed by 0x51F1A8, row added when non-zero): TMSTART 0x491154 "%d;%s%s;%s;%s;%s;%s%s" = shirt, initial + name, position (0x48F64C), status (& 2 Injured 0x4B6, & 5 Suspended 0x90E, else 0x5866C4 Playing 0x6F9 / Substitute 0x900 / Reserve 0x78F), "YE%.2d" / "RE%.2d" or "NULL" for the %o columns with YE<row> shown for yellow cards % 2 in competition types 0x11..0x14 (0x54FD87) and RE<row> for a suspension (OM_SHOW / OM_HIDE, ids 0x4910A8), the in-game FA<row> fitness column absent in the front end (0x586548 = 0); TMPOSITN 0x48F670 starters off slot 0 only, "%d;%s%s;%s"; TMKICKRS 0x48ECCC starters only, "%d;%s%s;%s%s" with ";Playing" (table 0x48ECB8). TMSTART LST2 short names + LST3 and TMKICKRS LAT1 = the 11-value NUMITEMSH grids (0x49142C / 0x4914B4) scrolled by AR01/AR02 / ARR1/ARR2 (OMSBAR_SCROLLRIGHT/LEFT), SLST moves LST1 + LST3 together. Reduction: FELD drag converts pixels with the player-shape scale (the exe keeps float offsets, 0x525EC0) |
| PLYREDIT / TEAMEDIT | 0x4F4E7C / 0x4F437C | exact: editor module 0x489D00..0x48BC64 in `ui/src/screens/team_management.cpp`, data in `gameplay/editor.hpp` (team buffer fields of 0x4ABD90 / player struct of 0x5202B0, packers 0x4AC974 custom.db cap 200 / 0x520914 cusplyr.db cap 3000 with clamps, sorted insert 0x4A8950, name 17 / 14 chars, player name initial ' ' when renamed). TEAMEDIT init 0x4F4B1C (side-0 team widget, STDB 19 stadium rows 0x489B00 ↔ code table 0x5832EC, CL01..03 23 colour rows, PL01..03 50/5/4 style rows, HMAW/KITT toggles 0x4F4C50/0x4F4CB8, CBX1..3 swatches = palette 0x5863BC, unused CBX3 0xFFC2C3B3), change codes 0x48B2AC (stadium, colours, styles, name; pack, fail → FCLG 0xA1E), STYL labels on highlight, PSX focus helpers 0x4F4D44. PLYREDIT init 0x4F5588 (TEX1 17 positions 0x48F600, TEX2 shirts 0..99 with taken-number skip 0x48AEAC, looks lists, TXT1..TX10 skill rows 0x583338 / labels, ATED page swap 0x58E1DC/0x58E248), change codes 0x48AFC8, points 0x48A564 (left = base sum − current; 0 locks every skill list at its value + 1 rows unless the name was set to SAUSAGE/sausage), PLYR rows "%c. %s" / custom "%s". Both: IC05 save prompt (FCLG 0xA19/0xA17 "%d" free or 0x827) → 0x521344 masks custom/cusplyr, FCLG 0x1F9 / 0x1A / 0x32D, SM_IORESULT clears the unsaved flags 0x66C3F4/0x66C3F0 (kept across visits), IC17 delete record / IC14 clear table (FCLG 0x121), back with changes → FCLG 0x9B1 restores the snapshot, enables 0x48A388, icon labels hidden after dialogs 0x48B910. Edit boxes (TMNM/PLNM, objecttype Edit): typing 0x50FE54, SWITCHMODE cursor/trim 0x510054, hilite in mode 1 0x50F958. PLY1 preview (objecttype 19, callbacks 0x405534/0x4057CC/0x4058AC/0x4059F0 via 0x48B960; data block 0x48BA58): `app/frontend_preview.cpp` renders the high model "shi" with the edited kit (FCDB words → `kitFromTeam`, keeper kit file = player id % 10), looks, MOAI clip ULSLGC5 (team) / GLJOGA1 (player) looped at dt·0x3C00/100, object at (−240,−250,1990) / (−250,−260,1990) render units under an identity view with focal half-angle 0xC80 (0x41A6F8), team mode turning 100 units per FE tick from yaw 0xA21C, jersey back slot = mirrored "hjfr" (0x405A93, no number), composited inside PLY1. [INFERENCE] yaw axis/sign (0x40ACA4 builds the matrix from 0x46DE60..0x46DF80, not decoded) and the day .lm gamma 235. Shortcut: FCDB shirts hold 6 bits, so custom shirts 64..99 wrap when applied to the match squads |
| LOADGAME / SAVEGAME | 0x4FC964 / 0x4FD0A4 | partial: 100 native slots (TEAM list, "Empty" FCLG 0x321), overwrite 0x66F, "Game Saved" 0x414 / errors 0x32F/0x32E, load route 0x4FCDF4 exact; native save v1 files (TMGT = packed xfer records only) migrate on load with empty tmmng/custom/cusplyr tables; rows 0x4FCCA4 "%s;%s": "Empty" | "" or "home v away" (FCLG 0xA3F; the NEXT chunk = original header +0 / +0x21, current match) | competition title (header +0x42) |
| LOADHIGH | 0x4FE2D4 | exact list/load: HIGH filled by 0x4FE574 with OMLIST_GETMAXITEMS = 128 rows (list default NUMITEMSH 1 × NUMITEMSV 0x80, 0x511924/0x51192D/0x511FF0); rows 0..99 with `<dataDir>/user/replay%02d.sav` carrying 'FIFA' at +0x1C (0x43B8E4) show the header name (+4), the rest "Empty" FCLG 0x321 with item status 4 (`gameplay::highlightHeader`). IC06 / selection (0x4FE648): CRC check 0x436788 else FCLG 0x33C; side league ids +0x14/+0x16 (0x48D690 → 0x66C64E[side]; written by 0x43B9D4 from 0x48D610 in modes 2/4 else 0x48D6A8 — the port keeps one league per side, `MatchPlay` host `saveHighlight`, which also stores the mode byte +0x10 from 0x63302B), teams +0x18/+0x1A (0x48D630), one-off competition 0x4AE6C4, mode byte +0x10 → loading screen (3 eload, 8..11 sload, else fload), match request with `MatchSetup::highlightSlot`. Playback: app/match_play playMatch / runMatchOffscreen play the slot as replay type 3 (MatchPlay::loadHighlight / playHighlight, docs/REPLAY_CUTSCENES.md) and return an empty result |
| CREDITS | 0x4FE7D8 | exact text sequence: DATA/FEART/CREDITS.TXT parsed by 0x4FEDF8/0x4FF048 (fields split on tab/newline; field 0 non-zero = new block titled by layout textID 0x48D4C0, field 2 = name), pacing 0x4FEABC (12 ticks then page 0x4FEBF0 + fade in, 38 ticks then fade out; title fades with its block), FAD2 font 8 for blocks 0x43..0x46 else 5, 10 names per page, end + 1 s → matchsel; Esc / mouse / IC02 → matchsel. Fade text objecttype 22 (0x51D004) implemented: VIS FONTID/ALIGN/LINEHEIGHT/FADESPEED/TEXTCOLOURID, alpha (step+1)·255/FADESPEED. VIDE background video id 0x17 played on INIT (0x4FE809/0x4FE86B, 160×240 at the object position, looping) and stopped on exit (0x4FE8E2/0x4FE96D/0x4FEA3F) — see FEVIDEO |
| DEBUGGER | 0x4FF138 | not reachable in the retail exe: its name string 0x575AD0 is referenced only by the registration 0x4FF124 and no goto names it (the DATA/FEART/DEBUGGER layout ships unused); not ported |

Exe data used at run time comes only from committed generated tables: `ui/src/exe_tables.inc`,
`ui/src/exe_screen_graph.cpp`, `gameplay/src/exe_tables.inc` (generator `reverse/gameplay/exe_tables.py`).
