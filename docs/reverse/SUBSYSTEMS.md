# FIFA99.EXE subsystem map

How the v1.1 executable is organised, reconstructed from call graphs, imports, strings and data references
(`/mnt/2nd4TB/FIFA99/generated/ghidra/FIFA99.EXE.refs.tsv`). Function names: `reverse/ghidra/names.csv`.
Confidence per edge is that of the named functions (see [FUNCTION_MAP.md](FUNCTION_MAP.md)).

```mermaid
graph TD
  CRT[Watcom CRT<br/>Watcom_cstart 0x52CAB0<br/>Watcom_CMain 0x554115] --> MAIN[main 0x435BF0]
  MAIN --> INIT[Game_initSystems 0x435A20]
  INIT --> REG[Registry<br/>0x401168 / 0x42E834]
  INIT --> THR[THRASH driver select/load<br/>0x4014A0 / 0x43E8E0]
  INIT --> TMR[100 Hz timer<br/>inittimer 0x45D510]
  INIT --> SND[EA sound library<br/>iSNDinit 0x4A4550 / iSNDloaddll 0x4A3F84]
  INIT --> INP[Input: joystick 0x497900, keyboard hooks]
  MAIN --> FE[Front end loop, hypothesis<br/>0x43ACE0 / 0x43ABB0]
  MAIN --> MATCH[Match_run 0x40A664]
  FE --> OPT[Options/saves<br/>0x43B0E8..0x43B4C8]
  FE --> FCDB[FCDB_loadAll 0x4A82C0]
  MATCH --> LOOP[MatchLoop_runPeriod 0x41B480<br/>30 Hz ticks]
  TMR --> LOOP
  LOOP --> SIM[Sim_frame 0x4550C0<br/>60 Hz frames]
  SIM --> CTRL[Input_updateControllers 0x466D40]
  SIM --> SCR[Script_tick 0x463DD4<br/>AISCRIPT.VIV cut-scenes]
  SIM --> BALL[Ball_update 0x476A80]
  SIM --> RULES[Match_updateRules 0x46F878<br/>clock, ball out, sequences]
  SIM --> TEAM[Team_updateTactics 0x4536A8<br/>formations GEN4TBLS.T]
  TEAM --> MOV[Motion_* 0x4CB47C..<br/>root motion from MOAI.VIV]
  LOOP --> RENDER[match renderer 0x403F90<br/>THRASH draw calls]
  RENDER --> THR
  SIM --> AUD[audio glue: crowd, speech<br/>Speech_init 0x433E34]
  AUD --> SND
  MATCH --> NET[Network lockstep<br/>IPX 0x547D50 / serial / modem]
  FILE[File layer<br/>FILE_* 0x497D50.., win\file.c 0x5280D0..<br/>BIG: typeofbigfile 0x461B00, locatebigentry 0x461E90<br/>Unpack_decode 0x4792A0 / RefPack 0x5079A4] --> FE
  FILE --> MATCH
```

## Subsystems

| Subsystem | Key functions | Imports / externals | Data files | Notes (confidence) |
|---|---|---|---|---|
| Runtime start-up | `Watcom_cstart` 0x52CAB0, `Watcom_winMainInit` 0x50BC40, `Watcom_CMain` 0x554115, `main` 0x435BF0 | KERNEL32 (command line, environment) | – | Watcom C/C++ 10.x console-style `main(argc, argv)`; window is created by the EA library (confirmed) |
| Window / threads | `openmainwindow` 0x496000, `Win_registerMessageHandler` 0x494AF0, `createthread` 0x496AA0, single-instance 0x496920 | USER32, KERNEL32 | – | message handlers registered per WM_* id; game runs on worker thread + message thread (strong) |
| Configuration | `Registry_readSetting` 0x401168, `Registry_readLanguageCdDrive` 0x42E834, command-line table 0x57E7B4 (`NO3DX`, `GAMMA`, `D3D`, `DS3D`, `MVER`, `SPH`) | ADVAPI32 | registry `HKLM\SOFTWARE\EA SPORTS\FIFA 99` | confirmed |
| Options / saves | `Options_load/save(Defaults)` 0x43B0E8–0x43B4C8; saved games 0x43A09C..; replays 0x436788 | file layer | `user\options.sav`, `default.sav`, `game%04d.sav`, `replay%02d.sav`, `*.db` | [OPTIONS_SAV.md](../formats/OPTIONS_SAV.md) (container confirmed) |
| Timer | `inittimer` 0x45D510, `Timer_mmCallback` 0x45D340, `Timer_threadProc` 0x45D170, `addtimer` 0x47FD00 | WINMM time* | – | 100 Hz; game tick 30 Hz derived in `MatchLoop_tickTimerCallback` 0x41B704 (confirmed) |
| File I/O | `FILE_startdevice` 0x497D50, `FILE_queueop` 0x498050, `FILE_completeop` 0x498B00, `FILE_addbig` 0x4990C0, `win\file.c` 0x5280D0 (CreateFile + file mapping), `initasync` 0x49B400 | KERNEL32 | – | asynchronous request queue serviced by a thread; BIG archives registered for lookup (strong) |
| Archives / compression | `typeofbigfile` 0x461B00 (`C0FB` → 1, `BIGF` → 2), `locatebigentry` 0x461E90, member load 0x461F90, `Unpack_decode` 0x4792A0, `RefPack_decompress` 0x5079A4, `RefPack_compress` 0x4A83B0, asset tables 0x57A720/0x57AF20/0x57B3E8 | – | *.BIG, *.VIV, *.T, *.FSH (packed) | pack codes 0x10/0x11 RefPack, 0x18, 0x30/0x32/0x34, 0x46, 0x4A (confirmed) |
| Rendering | `Thrash_selectDriver` 0x4014A0, `THRASH_opendll` 0x43E8E0, `Gfx_initThrash` 0x44B840, `inithal` 0x43F1F0, match renderer 0x403F90 / 0x4039B0 / 0x447380–0x447C30, DirectDraw 2D path `DDraw_create` 0x4B5730 (`win\ddraw.c`) | thrash\*.dll, DDRAW | FSH, PC models, LM, rparms.dat (colour/lighting table, `RenderParams_getRecord` 0x41A474) | [THRASH.md](THRASH.md); D3DTLVERTEX submission (confirmed) |
| Fonts / shapes / UI | `FONT_*` 0x4B3670.., `setfont` 0x45C3A0, `locateshape` 0x44E980, `convertshapetypex` 0x45EE80, popups 0x42D518 (`data\popups\pu*.lay`) | – | *.FFN, *.FSH, *.LAY | EA library (confirmed by self-names) |
| Video | `initvideowindow` 0x531C50, `makevideowindow` 0x531D40, `updatevideowindow` 0x531E70, `movevideowindow` 0x4EA200 | – | data\video\*.MAD | EA video player (confirmed names) |
| Sound | `iSNDinit` 0x4A4550, `iSNDloaddll` 0x4A3F84, `SNDplay` 0x49A760, banks `SNDbankcreate` 0x49AA00, streams `iSNDstreamcreate` 0x49E08C, MIDI `SNDmidiinit` 0x49C168, crowd `SNDcrowdinit` 0x49CD30, mixer `iSNDmixstart` 0x52BA78, 100 Hz client `iSNDserveradd100hzclient` 0x5276B8 | eacsnd.dll (19 exports, `_iSNDdirect*`; imports DSOUND!DirectSoundCreate) | *.BNK, *.ASF/*.STR, *.EAM, CMIDI.BNK, CROWD.BNK | EA "SND" library; EACSND.DLL is only the DirectSound back end (confirmed) |
| Commentary / AI audio | `Speech_init` 0x433E34, `Speech_playGroup` 0x434980, `Speech_readLanguageIndex` 0x435D20, `AiAud_tableName` 0x46A3AC, callback 0x43493C | sound library | speech.inf/.str, stitched.str, players/teams.off/.str, AUDSPC.W*, AUDSFX.W | group index = commentary event id (strong) |
| Input | `Input_registerDevices` 0x42E170 (readers `Input_readKeyboard` 0x42E2D0, `Input_readMouse` 0x42E3E4, `Input_readJoystick` 0x42E4B4 → `Joy_poll` 0x497900), keyboard state table 0x57F608 filled by `Win_onKeyMessage` 0x495570, `Input_readPadBits` 0x4664F8, `Input_updateControllers` 0x466D40, `Input_processController` 0x4668AC, `Input_buttonGesture` 0x4E1690, `Input_dispatchAction` 0x4E330C (handlers 0x58CCF8) | WINMM joy*, USER32 | – | 20 controllers × 0x1A4 at 0x664C5C; gesture tap/hold/double-tap, hold threshold 12 frames; default key map 0x57E130/0x57E188 (confirmed) |
| Match control | `Match_run` 0x40A664, `MatchLoop_*` 0x41AED0–0x41BA40, `Match_startPeriod` 0x454B14, `Match_buildPeriodTable` 0x454888, `Sim_advance` 0x454ED8, `Sim_frame` 0x4550C0 | – | – | [SIMULATION.md](SIMULATION.md) |
| Rules / referee | `Match_updateRules` 0x46F878, `MatchClock_update` 0x46FF60, `Rules_checkBallOut` 0x4705B4, `Match_onEvent` 0x470F98, `Match_setPhase` 0x455418, `MatchSeq_*` 0x471F78.. + handlers 0x581008 | – | – | confirmed core; several sequences open |
| Ball | `Ball_kick` 0x475430, `Ball_integrateTrajectory` 0x4761A4, `Ball_collideStep` 0x48407C, `Ball_consumeTrajectory` 0x47576C, `Ball_update` 0x476A80, `Pitch_setDimensions` 0x455930 | – | – | 16.16 fixed point, 180-frame forecast ring (confirmed) |
| Players / team AI | `Team_updateTactics` 0x4536A8, `Team_setMentality` 0x451750, `Motion_*` 0x4CB1E8–0x4CBA60, `Player_reset` 0x4BBA2C, `Formation_*` 0x4CE0D0–0x4CF678, `Team_buildMatchPlayerAttrs` 0x478B08 | – | GEN4TBLS.T (G99HD, G99{KO,PL,PK,FK,AT,DF}.FMT), MOAI.VIV (animation clips), AISEQS.TBI/AITMPS.TBI | confirmed layouts; decision logic largely open |
| Cut-scene scripts | `Script_loadAll` 0x40A240, `Script_register` 0x4625E0, `Script_tick` 0x463DD4, `Script_execCameraEvent` 0x46312C, `Script_execActorEvent` 0x4637B0, `Script_execSoundEvent` 0x463004 | – | AISCRIPT.VIV (`sctable.sti`, `*.sci`) | keyframed camera/actor/sound events, not AI bytecode (confirmed) |
| Database | `FCDB_loadAll` 0x4A82C0, `FCDB_loadFile` 0x4ADCC0, `FCDB_checkHeader` 0x4A69AC, `FCDB_bindTables` 0x4A69D8 | – | FCDB.DBI, FCDBPENG.DBI, FCDB_xxx.DBI, FC*.BIN text | header 'FCDB' v0x1F5, three tables (confirmed) |
| Networking | `ipxopensocket` 0x547D50, `Net_ipxBind` 0x548330, `Net_wsaStartup` 0x548010, `wsockopensocket` 0x558510, `NET_*` 0x547880–0x547BF0, `serialopen` 0x5490C0, TAPI modem `Tapi*` 0x4E6A40–0x4E72D0 | WSOCK32 (IPX datagrams, port 0x452), KERNEL32 comm | mltset.dat, mltdir.dat | IPX/serial/modem only, no TCP/IP lobby (confirmed); in-match lockstep (strong) |
| Memory | `creatememclass` 0x456440, `reservememadr` 0x456830 (alloc, 81 callers), `purgememadr` 0x456AB0 (free), `resizememadr` 0x456C20 | VirtualAlloc | – | EA memory classes (confirmed names) |
| Errors / logging | `Sys_fatalError` 0x485970, `Sys_debugLog` 0x4B80E0 | MessageBoxA, OutputDebugStringA | – | file/function/line globals 0x5832B8..C0 (confirmed) |

## Data flow during a match (strong)

1. Front end fills the settings block (0x633023…) and team selections; `Match_run` loads AI data
   (`Match_loadAIData` 0x40A354: GEN4TBLS.T, MOAI.VIV, AISEQS.TBI, AISCRIPT.VIV), builds player attribute
   records from FCDB and sets up the pitch.
2. The 100 Hz timer thread produces 30 Hz ticks; the match thread simulates 2 × 60 Hz frames per tick and
   renders once per loop iteration through THRASH.
3. Ball events (out of play, goal) → `Match_onEvent` → restart sequences / cut-scene scripts / popups /
   commentary groups; the clock ends periods via event 9.
