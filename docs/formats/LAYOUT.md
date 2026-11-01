# LAYOUT — front-end screen definitions (`.LAY` / `.VIS` / `.INC`, `FEMSG.BIN`)

Parser: `formats/src/layout.cpp` (`LayoutDocument`, `ScreenLayout`, `FemsgTable`). Screen loader,
draw commands and interaction: `ui/` (`f99_ui`). Renderer/graph tool: `f99-ui-render`.
Tests: `tests/test_layout.cpp`, `tests/test_ui.cpp`. EXE addresses are VAs in the unpacked retail
`FIFA99.EXE` (Watcom, register calling convention — Ghidra decompiles most of these functions
without their arguments, so facts below were confirmed against the disassembly).

Confidence: **confirmed** (EXE code + data agree), **strong** (data-consistent, renders correctly),
**medium** (one line of evidence), **low** (hypothesis).

## Where screens live

| Family | Location | Count | Shared art / fonts |
|---|---|---|---|
| Front end | `DATA/FEART/<NAME>/<NAME>.BIG` (+ loose copies) | 70 | `DATA/FEART/GLOBAL` |
| Pause menu | `DATA/BEART/<NAME>/<NAME>.BIG` (+ loose; `MESSAGE` loose only) | 47 | `DATA/BEART/GLOBAL`, `DATA/PAUSE` |
| In-game pop-ups | `DATA/POPUPS/PU*.LAY` + `.VIS` (no BIG, no INC) | 31 | `DATA/FE` fonts |

Every `.lay/.vis/.inc` inside a screen BIG is byte-identical to the loose copy next to it (324 of 324
compared). A screen BIG also contains every FSH the screen uses, stored by **base name** even when the
layout says `..\global\X.fsh` (strong). Extra loose layouts that are not screens: `PMOPTION3.LAY`,
`BIGPMBTN.LAY`, `TEST1` (hand-written developer test). The EXE builds the path with `"%s\%s.LAY"`
(0x4ea520, string 0x574e7c) and derives the companions by replacing the extension with `.inc` then
`.vis` (0x4eabd0, strings 0x574e88 / 0x574e90) — **confirmed**.

## Text grammar (all three files) — confirmed

Tokenizer 0x4eb6a4, line reader 0x4eaf74:

- CR/LF lines; cp1252. Leading/trailing blanks ignored; keys are case-insensitive (`stricmp` 0x460b20).
- `;` starts a comment to end of line, except inside `"..."` (`Format = "w37 ac {%s}" ; note`).
- `[NAME]` opens a section; text after `]` is ignored.
- `KEY = VALUE`; value is the rest of the line. A value fully enclosed in quotes is unquoted.
- `{PLATFORM}` prefix (`{PC}`, `{PSX}`) restricts the following key **or section header**
  (`{PSX}[LIST]` in `CREDITS.VIS`) to one platform (0x4eb19c reads the tag). The PC build applies
  unprefixed and `{PC}` lines.
- Lines that are none of the above are skipped (38 such lines on the disc: `-----` rulers, `/* ... */`
  script blocks in `TEST1.LAY`). The parser never throws; skipped lines are reported as warnings.

Header comments: LAY starts `;LAYOUT filename: <name>.lay` / `;Created by LayMagic v2.x`;
VIS starts `;Artist LAYOUT extension filename: <name>.vis`; VIS sections carry the tool comment
`;-- IMAGE --`, `;-- TEXT --`, `;-- BUTTON --  <fsh>` etc. (informational only).

## Structure and merge order

- **LAY**: `[screen]` (`numobjects=N`) then `[object 1]..[object N]`.
- **INC** (code-side) and **VIS** (artist-side): `[scrn]` for screen keys and `[<OBJECTNAME>]` sections.
- Screen keys: LAY `[screen]`, then INC `[scrn]`, then VIS `[scrn]` (0x4ea520 → 0x4ea78c) — confirmed.
- Object `N` (0x4ea8a4): the **integer value of the first key** of the section selects the class
  (0x4ea8c8 reads the line, 0x4b4b58 converts, 0x4880cc looks the class up) — LayMagic writes
  `objecttype=`, `TEST1` writes `type =` (confirmed). Then all LAY keys, then the INC section, then the
  VIS section with the same name (later values override; `Message` lines accumulate).
- Section lookup (0x4eacd8) compares the object name packed as a big-endian u32 (`'FRBN'` =
  0x4652424e) against the section table built by 0x4eac40 and returns the **first** match, so repeated
  sections (`MATCHSEL.INC [TRBN]`, `MATCHSEL.VIS [MTTL]`) contribute only their first copy — confirmed.
- Objects are read until EOF; `numobjects` is not used as the loop bound (all disc files agree anyway).

## Screen keys (`[screen]`/`[scrn]`, parsed by 0x4ea78c)

| Key | Meaning | Confidence |
|---|---|---|
| `NUMOBJECTS` | object count | confirmed (matches every file) |
| `ISPOPUP` | 1 = overlay screen drawn over the previous one | strong (name; set on dialogs) |
| `HILITEPANE` | object highlighted on entry | confirmed (MATCHSEL `QKBN` = first focus) |
| `TEXTCOLOUR` | 9 integers, `0x4493f8` writes a text-colour slot | medium; unused on the disc |
| `INCLUDE` | read another `%s.LAY` (0x4ea724, string 0x574e98) | confirmed code; only `TEST1` |
| `HOTKEYS` | flag (14× `HOTKEYS=0`) | low |
| `Message` | screen-level message lines | strong |

## Object classes (`objecttype`)

Registered by the 20 calls in 0x488000 (`mov eax,<type>; mov edx,<class>; call 0x488094`):

| Type | Class VA | Name here | Disc objects (loose LAY) | Draw model in `f99_ui` |
|---|---|---|---|---|
| 0 | 0x5170ec | image | 1072 | FSH entry `sname` (or `DEFAULTSHAPENO`/`SHAPEINDEX` index, or language tag when `TITLE=1`) at x,y |
| 1 | 0x51a964 | text | 914 | string `textID`, `fontID`, `textColourID`, `align` in box |
| 2 | 0x50e0ac | button | 880 | state shape (`normal/hilited/depressed/disabledShapeID`) + optional label |
| 3 | 0x5162d0 | (unnamed) | 0 | — |
| 4 | 0x5123e4 | list | 239 | contents supplied by screen code (not drawn statically) |
| 5 | 0x50d328 | bar | 49 | shape `sname`/`SHAPEINDEX` |
| 6 | 0x518618 | scroll bar | 26 | bar + thumb at `posBar`/`posThumb` |
| 7 | 0x50ccf0 | animation | 70 | first frame (`anim=first,last,secondsPerFrame,loop`) |
| 8 | 0x50c5a4 | animated button | 0 | — |
| 9 | 0x519cdc | slider | 10 | bar + thumb |
| 10 | 0x50ec20 | check box | 20 | `nBaseShapeID` + `on/offShapeID` (`default`) |
| 12 | 0x5165a4 | filled rectangle | 847 | `colour=0xAARRGGBB` box (0x44947c; alpha < 0xFF blends) — confirmed |
| 13 | 0x5165a4 | frame rectangle | 224 | 1-pixel outline in `colour` (0x449578, 4 edges) — strong |
| 14 | 0x50f674 | edit field | 10 | background `nShapeID` |
| 15 | 0x510b24 | formation pitch | 10 | runtime |
| 17 | 0x51b254 | cup bracket | 2 | runtime |
| 18 | 0x4afa44 | video | 2 | runtime |
| 19 | 0x517ad4 | (unnamed) | 2 | runtime |
| 20 | 0x511728 | (unnamed) | 0 | — |
| 21 | 0x51dde0 | chat box | 3 | runtime |
| 22 | 0x51d004 | fade text | 2 | runtime |

Type 11 (`TEST1` polygons) has no class in the retail EXE.

Common keys (generic handler 0x488104; class handlers run first through vtable +0x88):
`XPOSITION YPOSITION ZPOSITION WIDTH HEIGHT` (floats, 640×480 virtual space — every background is
640×480 at 0,0; confirmed), `OBJECTNAME` (4 chars), `FNAME`/`SNAME` (FSH file / entry tag),
`ALPHABLEND`, `TRANSPARENT[_50_PLUS_50|_100_PLUS_100|_100_MUNUS_100|_100_PLUS_25]`, `SCALABLE`,
`CLIPRECT x,y,w,h`, `HITTEST`, `GROUPID`, `BELONGID`, `HELPTEXTID`, `HELPPANEID`, `TEXTID`, `TEXTXY`,
`TEXTCOLOUR`, `SOUND`, `VPATH`, `ENABLEHILITE`/`DISABLEHILITE`, `MESSAGE`, `NUMMESSAGETABLES`.

Class keys (string xrefs of each class's property handler):

| Class | Handler | Keys |
|---|---|---|
| image | 0x516888 | FNAME SHAPEID SNAME SHAPEINDEX DEFAULTSHAPENO DEFAULTSHAPEID FLIPHV TEXTUREPOS TITLE LOADALL SETCLUTONCE SCALABLE TRANSPARENT ALPHABLEND TRANSPARENT_* NEEDCLUT NUMSHAPES |
| text | 0x51a844 | TEXTID FONTID ALIGN POSITION TEXTCOLOURID |
| button | 0x50d930 | FNAME SNAME NORMAL/HILITED/DEPRESSED/DISABLEDSHAPEID (N/H/P/DSHAPEID) TEXTID FONTID ALIGN TEXTOFFSET NORMAL/HILITED/DEPRESSED/DISABLEDTEXTCOLOURID (N/H/P/DTEXTCOLOURID) FLIPXY TEXTUREPOS |
| anim button | 0x50c05c | N/H/P/DANIM, N/H/P/DSEQUENCE, text keys as button |
| animation | 0x50caf8 | FNAME SEQUENCE FLIPXY TEXTUREPOS |
| bar | 0x50d088 | FNAME SNAME SHAPEID SHAPEINDEX DIRECTION MAXVALUE FLIPHV TEXTUREPOS |
| check box | 0x50e870 | N/H/P/DBASESHAPEID ON/OFFSHAPEID DEFAULT |
| edit | 0x50f048 | N/H/P/DSHAPEID CURFNAME CURSHAPEID CURBLINKTIME TEXTLENGTH TEXTWIDTH NUMLINES DOSCROLLH + text keys |
| formation | 0x5103ac | COLOR COLORHL FONTID FONTXY GHLID PHLID NUMBERS |
| list | 0x511ac0 | FORMAT ITEMWIDTH ITEMHEIGHT NUMCOLUMNS NUMLINES NUMITEMSH NUMITEMSV MAXITEMS ITEMTEXTLENGTH SHOWHILITE WRAPROUND SCROLLFLAGS AUTOREPEATRATE CURSORSHAPEID EDCURFNAME EDCURSHAPEID EDTEXTLENGTH DRAWTIMESETITEM + colours |
| rectangle | 0x516564 | COLOUR (`0x` + hex digits, parsed by 0x516724) |
| scroll bar | 0x517fa4 | BARSHAPEID THUMBSHAPEID POSBAR POSTHUMB DIMBAR DIMTHUMB DIRECTION TARGETID N/P/DARROW0/1SHAPEID POSARROW0/1 DIMARROW0/1 |
| slider | 0x519810 | N/H/P/DBARSHAPEID THUMBSHAPEID POSBAR POSTHUMB DIMBAR DIMTHUMB POSMIN POSMAX MINVALUE MAXVALUE DIRECTION |
| bracket | 0x51ae64 | BUBBLEFILE BUBBLESHAPE *SPACING *OFFSET *LENGTH MAXX/YSCROLL X/YSCROLLAMOUNT |
| fade text | 0x51ce4c | ALIGN FADESPEED FONTID LINEHEIGHT POSITION TEXTCOLOURID |
| chat | 0x51d838 | CURFNAME CURSHAPEID FONTID NSHAPEID NTEXTCOLOURID NUM*LINES *BOXWIDTH MAXDOCLINES DISABLESLEEP |

Notable semantics:
- `TITLE=1` (image) sets LOADALL and the language flag (`|= 9` at 0x516a9e): the entry is chosen by
  language — tags `ENGL FRAN GERM ITAL SPAN SWED DUCH BRAZ` (all title FSHs hold those 8; strong).
- `SHOW=0` (INC, 244 lines): created hidden; screen code shows it later (large icon variants
  `IL..`, "Please wait" overlays) — strong.
- Button text placement: `TEXTOFFSET dx, dy` from the object's top-left; `ALIGN` 0 left, 1 centred,
  2 right inside the box (text draw 0x51aa70: case 1 adds `(w - textWidth) * 0.5`, case 2 adds
  `w - textWidth`) — confirmed. Text is drawn at the box's top (`y` unchanged) — confirmed.
- FSH header position fields are authoring positions only; the layout position wins (`ICONEXIT` posX
  483 vs layout 581) — strong.
- Blending: the D3D driver (`D3DA.DLL` 0x60004358) enables SRCALPHA/INVSRCALPHA blending and an
  `alpha > 0` test once and never changes them, so every textured draw blends by texel alpha regardless
  of `ALPHABLEND` (confirmed for D3D; the software path is not analysed).

## Strings, fonts, colours

- **textID** is not an FCLG index: text classes call 0x48d4c0, which reads the static u16 table at
  0x5835c4 (5863 entries, 0xFFFF = none, followed by `"0123456789abcdef..."`); the result indexes the
  `FC<lang>.BIN` string list (all 8 languages share indices). `3889 → 1716 "PRESS ANY BUTTON"`,
  `5303 → 890 "FRIENDLY"`, `4047 → 1649 "OPTIONS"` — confirmed. The strings themselves always come
  from the user's `FC<lang>.BIN`.
- **fontID** (front end and pause menu): table 0x57f288, loaded by 0x4492f0 as `"%s%s"` of
  `"global\"` + name: `0 TRIP8BI, 1 TRIP10B, 2 TRIP10BI, 3 TRIP14B, 4 TRIP7B, 5 TRIP11B, 6 TRIP11BI,
  7 TRIP14B, 8 TRIP9B` (`.FFN`, from `DATA/FEART/GLOBAL` or `DATA/BEART/GLOBAL`) — confirmed.
- **fontID** (pop-ups): in-game table 0x57eb78 loaded from `data\fe\` by 0x436e18: `0 TRIP8B,
  1 TRIP10B, 2 TRIP10BI, 3 TRIP12B, 4 TRIP7B, 5 TRIP7B` (alternative set 0x57eb90 has slot 5 NULL) —
  confirmed table, medium that pop-ups use it.
- **textColourID**: table 0x57f2b4, 16 × {ARGB colour, ARGB shadow}: 0 FFFFFF, 1 FFFF50, 2 590000,
  3 404040, 4 182A46, 5 3B3D2E, 6 545741, 7 D4D3C7, 8 FAB700, 9 182A46, 10 646B80, 11 00497C,
  12–15 FFFFFF (15 with black shadow); all alpha FF — confirmed values; shadow offset +1,+1 is low.
- **Help pane**: buttons carry `helpTextID`; the text object `HELP` (no `textID`) shows the focused
  object's help (generic keys `HELPTEXTID`/`HELPPANEID`) — medium (MATCHSEL shows "QUICK START").

### Provenance of the EXE-derived tables

The EXE is never read at run time. `reverse/ui/exe_tables.py FIFA99.EXE > ui/src/exe_tables.inc`
extracted, once, from the unpacked retail `FIFA99.EXE` (sha1 `115cd2079eee259ddb3c585502e9d0e82eea71b2`,
1 801 728 bytes; VA = file offset + 0x402000 in DGROUP) only numbers and font file names:
textID → string index (VA 0x5835c4, 5863 × u16), front-end fontIDs (VA 0x57f288, 9 names), pop-up
fontIDs (VA 0x57eb78, 6 names), text colours (VA 0x57f2b4, 16 × 2 u32). The generator asserts the
table bounds (digit string after the textID table, `.ffn` names). The screen graph in
`ui/src/exe_screen_graph.cpp` comes from the same EXE via `reverse/ui/screen_graph.py` (screen and
object names plus VAs only).

## Messages — confirmed grammar (0x488104), 0x20-byte records

`Message = trigger, triggerParam, keyMask, target, send, param1, param2[, flag[, sfx]]`

| Field | Stored | Values on the disc |
|---|---|---|
| trigger | +4 u16 symbol (FEMSG) | OM_BUTTON_UP 4648, OM_HILITE 566, OM_BUTTON_DOWN 451, OM_UNHILITE 425, OM_SWITCHMODE 130 |
| triggerParam | +8 int | 0 |
| keyMask | +0xC: optional `-`, FEMSG symbol or integer (0x488a68) | FEJ_MOUSEL 1140, 0 1121, FEJ_RIGHT/LEFT/BUTC/BUTZ/DOWN/UP/BUTA/BUTR… (`FEJ_BTNA` ×4 is a typo → 0) |
| target | +0x10: `0` screen, `this`, object name or `GRPn` group (0x488a30) | name 3768, 0 1770, GRP* 580, this 102 |
| send | +0x14 u16 symbol | OM_HILITE 1779, SM_PROCESS_SELECTION 949, SM_GOTO_SCREEN 684, OM_HIDE 381, … |
| param1, param2 | +0x18 int, +0x1C symbol/int | mostly 0 |
| flag | +0: 1 → 1, 0 → 0, other → 0xFF | 0 1225, 1 1193, none 419, -1 81, null 6 (meaning low) |
| sfx | +1 u8 FESFX symbol | FESFX_* |

Lines with 7/8/9 fields: 3296 / 2585 / 339. Reading: when the object receives `trigger` with input
matching `keyMask`, `send` goes to `target`. Focus navigation is data: `OM_BUTTON_UP, 0, FEJ_RIGHT,
ESBN, OM_HILITE` (strong, reproduced by `Screen::navigate`). `SOUND = FESFX_A, FESFX_B` clears the
listed bits of a 0xFF mask at +0x85 (confirmed code; meaning "enabled sounds" medium).

## FEMSG.BIN — confirmed

`DATA/FEART/FEMSG.BIN` = `DATA/BEART/FEMSG.BIN` (identical), loaded by 0x4eba2c. 252 records of
72 bytes: `u8 kind (=1)`, `char name[67]` (NUL padded), `i32 value`; CD trailer `"\0cRC"+4`.
SM_* 0–37 (screen messages), OM_*/OM<class>_* 37–219, FEJ_* input bits (`FEJ_MOUSEL 0x40000000`,
`FEJ_BUTC 0x40000`, `FEJ_UP 0x4000000`, …, `FEJ_CR 13`, `FEJ_ESC 27`), FESFX_* 0–7.

## Screen graph

`SM_GOTO_SCREEN` carries no destination: each screen's C handler decides from the sending object.
Handlers are registered by `0x485f34(name, handler)` and switch with `0x45b618(name)`; the sender is
compared as a packed u32 name (`cmp eax,0x4652424e` = `FRBN`). `reverse/ui/screen_graph.py` walks
every handler's basic blocks back from each `mov eax,"<screen>"; call 0x45b618` to the comparing
`cmp`; the result (229 edges from 49 screens, 100 with a recovered object) is embedded in
`ui/src/exe_screen_graph.cpp` and emitted by `f99-ui-render` as `screen_graph.json`/`.dot` together
with every data-side `SM_GOTO_SCREEN/SM_FORWARD/SM_BACKWARD` message.

Match Select (handler 0x4ebd74, verified by hand against the disassembly):

| Button | Destination | | Button | Destination |
|---|---|---|---|---|
| FRBN Friendly | fteam | | TRBN Training | tteam |
| QKBN Quick start | fcontrol | | OPBN Options | foption |
| SEBN Season | seasmenu | | TMBN Team management | tmmenu |
| GGBN Golden goal | gteam | | PEBN Player edit | plyredit |
| ESBN Euro. Dream League | eteam | | TEBN Team edit | teamedit |
| MLBN Multiplayer | mltiplyr | | HLBN Highlights | loadhigh |
| IC06 Load | loadgame | | IC07 Credits | credits |
| IC01 Exit | quit dialog (0x48a2c0) | | | |

Other examples: `pmpausg` INST→pmreplay, CAMS→pmcamera, TMAN→pmteam1, CTRL→pmcntrl, OPTN→pmoption,
MATC→pmmatch; `eteam` IC02→matchsel, IC03→egroup; `tteam` IC03→tcontrol. Edges with object `-` are
state dependent (mode variables, back navigation). Screens whose handler is registered by other means
(`seasmenu`, `foption`, …) have no recovered edges.

## Coverage (retail CD, `f99-ui-render`, tests)

- 400 loose + 324 in-BIG layout documents parse; 148 screens load and render.
- References: 2714 resolved; unresolved 0 text, 0 font, 56 image — all 56 are absent from the disc:
  PSX `.psh` art of `DEBUG_PSX` (29), `Message.fsh/Yes.fsh/No.fsh` of `BEART/MESSAGE` and `JUNK1` (5),
  `Texture1.fsh` of `POPUPS/TEXTURES` (2), and shape `CHOF` missing from `FEART/GLOBAL/PLAY.FSH`
  (checkbox "off", 20 in `EFIXTURE`/`SFIXTURE`).

## Key inventory (loose files, case-folded, all platforms)

| Key | LAY | VIS | INC |
|---|---|---|---|
| `MESSAGE` | 71 |  | 6149 |
| `FNAME` | 4459 | 2 | 124 |
| `SNAME` | 4374 |  | 180 |
| `WIDTH` | 4416 | 4 | 6 |
| `XPOSITION` | 4416 | 1 | 4 |
| `YPOSITION` | 4416 |  | 4 |
| `HEIGHT` | 4416 |  | 4 |
| `OBJECTNAME` | 4416 |  |  |
| `OBJECTTYPE` | 4398 |  |  |
| `ZPOSITION` | 4396 |  | 2 |
| `FONTID` | 11 | 1884 | 158 |
| `ALPHABLEND` | 75 | 1124 | 169 |
| `ALIGN` | 3 | 1140 | 110 |
| `TEXTCOLOURID` |  | 1169 | 18 |
| `COLOUR` | 1071 | 2 |  |
| `DISABLEDSHAPEID` | 877 |  | 12 |
| `NORMALSHAPEID` | 877 |  | 4 |
| `DEPRESSEDSHAPEID` | 877 |  | 4 |
| `HILITEDSHAPEID` | 877 |  | 4 |
| `SOUND` |  |  | 832 |
| `NUMMESSAGETABLES` |  |  | 805 |
| `TEXTID` |  | 801 |  |
| `HELPTEXTID` |  | 773 | 3 |
| `FORMAT` | 2 | 345 | 177 |
| `CLIPRECT` | 5 | 350 | 160 |
| `ITEMWIDTH` | 2 | 310 | 156 |
| `NORMALTEXTCOLOURID` |  | 413 | 28 |
| `ITEMHEIGHT` | 2 | 253 | 173 |
| `GROUPID` |  | 1 | 413 |
| `LOADALL` |  |  | 369 |
| `HILITEDTEXTCOLOURID` |  | 362 | 1 |
| `TRANSPARENT_100_MUNUS_100` |  | 318 |  |
| `NUMLINES` | 2 | 128 | 183 |
| `NUMCOLUMNS` | 2 | 120 | 173 |
| `SHOW` |  | 5 | 289 |
| `SHOWHILITE` | 2 | 91 | 164 |
| `NUMITEMSV` | 2 | 13 | 234 |
| `NUMITEMSH` | 2 | 15 | 225 |
| `CURSORSHAPEID` | 239 |  |  |
| `SFX` | 1 |  | 218 |
| `DEPRESSEDTEXTCOLOURID` |  | 182 | 2 |
| `DIRECTION` | 12 | 83 | 62 |
| `WRAPROUND` | 1 | 37 | 116 |
| `NUMOBJECTS` | 148 |  |  |
| `DEFAULTSHAPENO` |  |  | 146 |
| `SHAPEINDEX` | 4 |  | 130 |
| `BELONGID` |  |  | 118 |
| `TEXTOFFSET` | 117 |  |  |
| `ANIM` | 1 | 69 | 42 |
| `MAXITEMS` |  | 35 | 68 |
| `HILITEPANE` | 1 |  | 94 |
| `ISPOPUP` | 1 |  | 82 |
| `DISABLEDTEXTCOLOURID` |  | 71 | 2 |
| `NEEDCLUT` |  |  | 72 |
| `TITLE` |  | 67 |  |
| `MAXVALUE` | 7 | 3 | 48 |
| `THUMBSHAPEID` | 45 |  |  |
| `DIMBAR` | 44 | 1 |  |
| `POSBAR` | 44 |  |  |
| `TARGETID` | 4 |  | 40 |
| `ITEMTEXTLENGTH` |  | 1 | 42 |
| `DIMTHUMB` | 40 |  |  |
| `POSTHUMB` | 40 |  |  |
| `BARSHAPEID` | 30 |  |  |
| `VPATH` | 24 |  |  |
| `ONSHAPEID` | 23 |  |  |
| `NBASESHAPEID` | 23 |  |  |
| `HBASESHAPEID` | 23 |  |  |
| `DEFAULT` | 3 | 20 |  |
| `POSMAX` | 4 | 7 | 11 |
| `SCALABLE` | 4 | 16 | 1 |
| `POSMIN` | 4 | 7 | 9 |
| `OFFSHAPEID` | 20 |  |  |
| `DBASESHAPEID` | 20 |  |  |
| `PBASESHAPEID` | 20 |  |  |
| `TYPE` | 18 |  |  |
| `AXY0` |  |  | 16 |
| `AXY1` |  |  | 16 |
| `AXY2` |  |  | 16 |
| `AXY3` |  |  | 16 |
| `AXY4` |  |  | 16 |
| `TEXTWIDTH` | 11 | 2 | 2 |
| `MINVALUE` | 3 | 3 | 8 |
| `NBARSHAPEID` | 14 |  |  |
| `HBARSHAPEID` | 14 |  |  |
| `HITTEST` | 1 |  | 13 |
| `NSHAPEID` | 13 |  |  |
| `DSHAPEID` | 13 |  |  |
| `PSHAPEID` | 13 |  |  |
| `HSHAPEID` | 13 |  |  |
| `VERTEX` | 12 |  |  |
| `NUMBERS` |  |  | 10 |
| `FONTXY` |  |  | 10 |
| `COLOR` |  |  | 10 |
| `COLORHL` |  |  | 10 |
| `FID` | 10 |  |  |
| `PID` | 10 |  |  |
| `PHLID` | 10 |  |  |
| `GID` | 10 |  |  |
| `GHLID` | 10 |  |  |
| `CID` | 10 |  |  |
| `AID0` | 10 |  |  |
| `AID1` | 10 |  |  |
| `AID2` | 10 |  |  |
| `AID3` | 10 |  |  |
| `AID4` | 10 |  |  |
| `CURFNAME` | 10 |  |  |
| `CURSHAPEID` | 10 |  |  |
| `AUTOREPEATRATE` |  |  | 10 |
| `PBARSHAPEID` | 8 |  | 1 |
| `DBARSHAPEID` | 8 |  | 1 |
| `SEQUENCE` | 1 | 8 |  |
| `N` | 8 |  |  |
| `HOTKEYS` |  |  | 7 |
| `TEXTLENGTH` | 1 | 2 | 4 |
| `SHAPEID` | 7 |  |  |
| `NUMSHAPES` |  |  | 5 |
| `NUMEDITBOXLINES` | 1 | 1 | 2 |
| `BUBBLEFILE` |  |  | 4 |
| `TEXTYOFFSET` |  |  | 4 |
| `SCOREXSPACING` |  |  | 4 |
| `HLINEXOFFSET` |  |  | 4 |
| `HLINEYOFFSET` |  |  | 4 |
| `HOMESCOREYOFFSET` |  |  | 4 |
| `AWAYSCOREYOFFSET` |  |  | 4 |
| `VLINELENGTH` |  |  | 4 |
| `BRACKETYSPACING` |  |  | 4 |
| `TEAMYSPACING` |  |  | 4 |
| `HLINELENGTH` |  |  | 4 |
| `ROUNDXSPACING` |  |  | 4 |
| `LOOP` | 4 |  |  |
| `PTEXTCOLOURID` | 1 | 1 | 1 |
| `HTEXTCOLOURID` | 1 | 1 | 1 |
| `DISPBOXWIDTH` | 1 |  | 2 |
| `EDITBOXWIDTH` | 1 |  | 2 |
| `NUMDISPBOXLINES` | 1 |  | 2 |
| `EDCURFNAME` |  | 1 | 2 |
| `EDCURSHAPEID` |  | 1 | 2 |
| `EDTEXTLENGTH` |  |  | 3 |
| `FADESPEED` |  | 2 |  |
| `LINEHEIGHT` |  | 2 |  |
| `DRAWTIMESETITEM` |  |  | 2 |
| `XSCROLLAMOUNT` |  |  | 2 |
| `YSCROLLAMOUNT` |  |  | 2 |
| `BUBBLESHAPE` |  |  | 2 |
| `NARROW0SHAPEID` | 2 |  |  |
| `PARROW0SHAPEID` | 2 |  |  |
| `DARROW0SHAPEID` | 2 |  |  |
| `NARROW1SHAPEID` | 2 |  |  |
| `PARROW1SHAPEID` | 2 |  |  |
| `DARROW1SHAPEID` | 2 |  |  |
| `POSARROW0` | 2 |  |  |
| `POSARROW1` | 2 |  |  |
| `DIMARROW0` | 2 |  |  |
| `DIMARROW1` | 2 |  |  |
| `TRANSPARENT` |  |  | 1 |
| `REPEAT` | 1 |  |  |
| `:TEXTID` |  | 1 |  |
| `DISABLESLEEP` |  |  | 1 |
| `INCLUDE` | 1 |  |  |
| `NANIM` | 1 |  |  |
| `HANIM` | 1 |  |  |
| `PANIM` | 1 |  |  |
| `NSEQUENCE` | 1 |  |  |
| `HSEQUENCE` | 1 |  |  |
| `PSEQUENCE` | 1 |  |  |
| `WRAP` | 1 |  |  |

## Open questions

- Software-renderer handling of non-`ALPHABLEND` images; `TRANSPARENT_*` blend modes.
- Message `flag` field meaning; `HOTKEYS`; classes 3, 19, 20.
- Destinations of handlers not registered through 0x485f34.
