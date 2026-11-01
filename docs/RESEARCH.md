# FIFA 99 technical research summary

Sources: game CD (`FIFA 99 (Europe) (En,Fr,De,Es,Nl,Pt,Sv)`), installed RIP copy, official patch
archive, GALAH Direct3D patch 1.03 + its PDF, the scanned English manual (OCR), `readme.txt`
(10/23/98), SuiMachine/FIFA99-Installer (Inno Setup script), My Abandonware listing.
PCGamingWiki was behind a Cloudflare challenge at research time (not read; noted, not retried).

## Releases and executables (confirmed by inspection)
| File | Size | Notes |
|---|---|---|
| CD `Fifa99.exe` (5 Nov 1998) | 1 043 456 | Sections `AUTO`, `.bss`, `.cms_t`, `.petite`: Petite-packed with an EA CMS CD-check stub (`CMS16.DLL`, `CMS32_NT.DLL`, `cms32_95.dll` on CD). Not unpacked by this project. |
| Installed `FIFA99.EXE` | 1 801 728 | Unpacked; Watcom linker (segments `AUTO`/`DGROUP`, linker 2.x). Contains `$FIFAVER$FEVpatch1`, `VERSIONV5-0-2` markers → patched build. Static-analysis target. |
| `THRASH/*.DLL` | — | THRASH renderer back-ends: `D3DA` (Direct3D), `VOODOOA`/`VOODOO2A` (Glide), `POWERVRA`, `RAGEA` (ATI), `VERITEA` (Rendition); RIP adds `dxa.dll`. Software rendering lives in the exe. |
| `EACSND.DLL` | 45 056 | EA sound library. |

Imports of the installed exe: GDI32, ADVAPI32 (registry), USER32, KERNEL32, WSOCK32 (network),
WINMM (timers/joystick/MIDI), DDRAW. No DSOUND/DINPUT import: sound via EACSND.DLL, joystick via
WINMM (to be confirmed by `docs/reverse/`).

Official patch (`fifa99patch.exe`, Feb 1999, = version 1.11 per GALAH PDF): `patchit.exe`,
`patch.ini`, updated `voodoo2a.dll`, pitch textures (`pitchm*.fsh`), `adboard2.fsh`,
`legalscr.big`, `3ddata.exe/.dat` and per-language readmes. Details: `docs/reverse/PATCH_1_1.md`.

GALAH 3D patch 1.03 (2003): new THRASH `dxa.dll` (D3D, DirectX 7+) and `voodoo2a.dll` (Glide3x),
EA 3DSetup 2001. Enables 640×480…1024×768 and triple buffering; requires patch 1.11 for higher
resolutions → resolution support depends on exe + THRASH driver cooperation.

## Installation layout (confirmed against CD and installer script)
`FIFA99.EXE`, `EACSND.DLL`, `FIFA99.ICO`, `DATA/`, `THRASH/`, `SETUP/`, `USER/` (saves:
`options.sav` 57 bytes starting `AFIFAFIF`; `mltset.dat` multiplayer settings with "Machine Name",
"Game Name"). Registry `HKLM\SOFTWARE\EA SPORTS\FIFA 99`: `3D Card`, `3D Device Description`,
`CD Drive`, `D3D Device`, `Group`, `Hardware Acceleration`, `Install Dir`, `Language`,
`Thrash Driver` (e.g. `voodoo2`), `Thrash Resolution` (`640x480`), `Triple Buffer`.
The CD install copies DATA from CD on demand (larger install = less CD access).

## Data directories (CD)
| Dir | Content (magic) |
|---|---|
| `DATA/AUDIO/{CHANTS,CRWD,MUSC,SFXS,SPEECH}` | `BNKl` banks, `BIGF` crowd banks with `MIDx`, `SCHl` streams (`.ASF` music, `.STR` speech), `CRDl` crowd, `.INF/.OFF` speech index |
| `DATA/BE`, `DATA/BEART` | Back-end (in-match): `ANIM.BIG` (625 animations), FSH art, pause-menu screens (`PM*` BIGs with `.LAY/.VIS/.INC` text layouts) |
| `DATA/FE`, `DATA/FEART` | Front-end menus: `FNTF` fonts, per-screen BIGs |
| `DATA/CMN/AI` | `AISCRIPT.VIV` (.SCI/.STI AI scripts), `MOAI.VIV`, `GEN4TBLS.T` formation tables (KO, PL, PK, FK, AT, DF) |
| `DATA/CMN/AIAUD` | event→speech/SFX tables |
| `DATA/CMN/FE` | `FCDB*.DBI` database per language, `FC*.BIN` text |
| `DATA/PLAYER` | `PCMD` models in BIGs, `CMAP` colour maps, 68 texture files |
| `DATA/STADIUM` | generic stadiums GEN1–6, Old Trafford(MANC?), San Siro(MILA?), Munich(MUNI?), Paris(PARI?), practice(PRAC); pitch/adboard FSH |
| `DATA/VIDEO` | `MADk` EA MAD video + ASF audio (team intros, e.g. `BARCELO.MAD`) |

## Gameplay features (manual + readme)
Modes: Quick Start, Friendly, Golden Goal (1–10 goals), Training drills, European Dream League
(20 clubs, groups → home/away semis → final), Season (leagues of Belgium, Brazil, England, France,
Germany, Italy, Netherlands, Portugal, Scotland, Spain, Sweden, USA; three European cups; custom
league 2–24 teams; custom cup round-robin + knockout), Multiplayer (IPX network, modem, serial —
lockstep: readme notes desync from input timing, implying deterministic simulation), Highlights
(saved replays, free cam), Load Game (100 slots; each save carries its own database).
Team management: line-up, formations, strategy, positioning, IGM presets 1–3 switchable in play,
kick takers, transfers (bankroll, 16–25 players/club), player edit (10 skills, appearance,
position), team edit. Player attributes: Acceleration, Agility, Ball control, Creativity,
Fitness, Header accuracy, Shot power, Shot accuracy, Speed, Tackles, Aggression.

Controls (default keyboard per manual table): arrows move, S pass/switch, D shoot/tackle,
W speed burst, A lob/slide, Q evade/foul, E through pass, Ctrl/Alt skill mode 1/2, Esc pause,
Space IGM, C/V/X/Z in-game tactics (offside trap, attacking press, through-ball run, wing-back run).
Gamepad: 10-button "Gamepad Pro" layout is the reference. Skill moves, one-touch play, volleys,
headers, goalie charge/pickup/throw, dead-ball normal/receiver/target modes, ball spin (L2/R2),
penalty kicker/goalie controls.
Hotkeys: FE F1 Match Select…F12 Quit; in-game F1–F8 cameras (Tele, Sideline, Action, Goal,
Stadium, Shoulder, Ball, Tower), F9 chat, F10 quit match, 1–8 menus/radar, T/Y detail, =/- screen size.
Mouse-driven front end; joysticks only in match and controller select.

## Graphics
Software renderer at 640×480 (in exe, with screen-size and detail hotkeys) plus THRASH
hardware drivers. Patched D3D/Glide drivers allow up to 1024×768. Widescreen did not exist.
