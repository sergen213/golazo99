# Playable match (`app/match_play.*`, lib `f99_match_play`)

Glue that turns the reconstructed simulation into a playable match: front-end `gameplay::MatchSetup`
-> `f99_sim` -> `presentation::MatchScene` + `f99_match_audio`, with `f99_input` pad words, the
original pause screen and the result back to the front end.

```
fifa99 --scene match [--home 110 --away 69] [--seed N] [--half 0..6] [--camera tele|...]   window
fifa99 --scene match --match-ticks 2700 --match-shots 0,300,900,2700 --screenshot /tmp/m.png  offscreen
       [--match-input pads.txt] [--match-audio /tmp/m.wav]
fifa99 --scene frontend                       kick-off on the controller screen plays the match
SDL_VIDEO_DRIVER=offscreen fifa99 --scene match --smoke --match-ticks 150   window path, stops after N ticks
fifa99 --scene frontend --fe-script ... --screenshot fe.png --match-ticks N   offscreen FE -> match -> FE
fifa99 --scene match ... --perf-report perf.md [--present fifo|mailbox|immediate]   profile (docs/PERFORMANCE.md)
```

`--scene match` builds a friendly through the gameplay layer (`Game::load`, options.sav or the exe
defaults, keyboard on the home side, `makeMatchSetup`). Offscreen PNGs are `<stem>_t<tick>.png`.
Pad script lines: `<tick> <controller> <pad bits hex>` (bits as `Input_readPadBits` 0x4664F8; the
word stays until the next line for that controller).

## Timing

`SimRunner::tick()` is one 30 Hz game tick (`MatchLoop_stepTick` 0x41B8AC, dt 0x20000). `TickClock`
converts wall-clock milliseconds into ticks (`MatchLoop_tickTimerCallback` 0x41B704 feeds the loop
from a timer) and keeps the fraction of the next tick as the render alpha (the exe's `DAT_0057F5E4`,
used by `FUN_00468370` to interpolate two records). Pad words are sampled once per tick
(`Input::sample`), so the sim state depends only on the tick count and the per-tick pad words, never
on the frame rate (`test_matchplay` runs the same script at 7/16/33/50 ms frames and compares
`stateHash`). Like the exe's 100 Hz timer (+30 per 10 ms callback, a tick per 100) and
`MatchLoop_runPendingTicks` 0x41B764, every pending tick runs: after a stall the whole backlog is
simulated before the next frame (no cap).

## World -> MatchSnapshot (what the exe's renderer reads)

The exe renders from a per-frame record built by `FUN_004688CC` and read back (interpolated) by
`FUN_00468370` for `Players_draw` 0x411F64. `snapshotOf` reproduces its fields:

| record | source | snapshot |
|---|---|---|
| per player +0..+4 (i16 x,y,z) | player +0xBC pos >> 16; outside +-32000 -> 0x7D10 | `PlayerView::pos` |
| player list / count | team lists 0x65A454 / 0x65A81C, `playerCount & 0xF` (sent-off players are absent) | `visible` |
| anim word (`FUN_00504730`) | newest instance of the controller (ctl+0x10 head): clip = name record +0x0A, mirror = +0x20 bit 0, time = +0x28, yaw = +0x50 | `clip` (MOAI.VIV index by clip name), `clipTime` = time / 256 (60 Hz frames), `mirror`, `facing` |
| no instance | zero block 0x58E960 | clip 0, time 0 |
| referee (+0x2D8) | M 0x66764C (pos 0x667650), controller 0x6675F8 = `players[kReferee]` | `officials[0]` |
| ball (+0x2E0..+0x2E8) | posI 0x669148, roll phase 0x6691DC, heading 0x6691E0 | `ball` |
| possessor | 0x669254 (`Cam_getPossessor` 0x4C2E50) | `possessor` |

HUD (`HUD_drawScoreClock` 0x4379FC): score 0x65E050, clock `MatchClock_toGameSeconds` 0x437BF8
(evaluated on a copy because it writes the added-time global 0x57EC24), half 0x65F224, indicator
for the players controlled by the first two humans (controller +0x19C). Attack direction: team side 0
defends `goalLineZ[0]` = -halfLength. Shirt number and skin tone come from the sheet's squad entry of
each player (`dbPlayer`), so line-up changes keep the right faces' numbers.

Poses: each view carries the exe pose (`sim::Anim_renderPose`, 0x468220: cross-fades, head look, body scale;
replays: `recordPose` 0x504A18 / 0x504BBC from the record, including its partner and 1/4-frame time); see
docs/MATCH_RENDERING.md. Linesmen are not part of the record and the exe draws none.

## Setup mapping

- Stadium: options +0x21 code -> name pointer of the 0x30-byte record at 0x57C688 + code*0x30 (loader
  `FUN_0041C3C8`, EAX = code): GEN1 MANC GEN6 MILA GEN5 GEN3 MUNI GEN1 GEN1 GEN5 GEN4 PARI GEN3 GEN4
  GEN1 GEN2 GEN3 GEN2 GEN2 PRAC. Training (sim mode 1) forces record 0x13; the FE's Training mode (5)
  is mapped to it.
- With Cinemas enabled, Quick Start uses the default corner entrance. Friendly uses the selected
  stadium: Turin, Kiev, Trondheim and Copenhagen have a tunnel near halfway; the others use a corner.
  Each entrance has two Friendly walk-outs with three camera tracks each. Restart advances the match
  seed by 12 and keeps the last walk-out selection. The camera draw can repeat.
- Time of day: loader string "ddnn"[0x65EF10] -> 2/3 = night (FE value 1 day, 2 night).
- Pitch surface: "chrsw"[0x65EED4] = `options.surfaceColumn`.
- Kits: `presentation` selects them with `selectMatchKits` (0x4744B8) from the two teams; the FE's
  home/away kit button (`MatchSetup::kits`) is not applied.
- `Options::rules |= 0x10` (match loader 0x41085F), human bindings via `SimRunner`'s
  `Input_assignController` 0x4554C0 calls (one per human: controller c = c-th device with a side,
  device type 0).

## Audio

Every new sim event goes to `audio::match::Director::onEvent` with the world values its detectors
read (`audioEvent`: ball posI, speed 0x668460, apex 0x668470, kick power player +0x198; for goals
the scorer posI -> goal-centre distance, the `else` branch of 0x4D7FE8 since the commentary kicker
memory 0x667294 is not simulated [inferred target point]); `Director::update` and
`Player::advance` run each tick with `totalFrames`. Windowed: live OpenAL mixer; offscreen: timeline
only, optionally mixed to WAV with `--match-audio`. The SFX set (GAME0x/PLRS0x, random in the exe
0x433D0C) is fixed to 0.

## Controls

Keyboard/gamepad bindings from settings.ini (`f99_input`). F1..F8 cameras (`Match_handleKeys`
0x41AF54), ESC or the pad pause bit 0x2000 open the pause menu. Auto replay after a goal (options +0x25, local
matches only): a 13-frame fade (0x4051B4) on entry and exit; ESC / the pad pause bit skip it (0x41BB49), F1..F8
are ignored while it plays. Cut-scenes (AISCRIPT engine, camera mode 25) play at restarts, goals, bookings,
half-time and full-time (docs/REPLAY_CUTSCENES.md).

### Pause screens

The in-match screens (`DATA/BEART/PM*`) run on the front-end runtime: `ui::FrontEnd(res, game, nullptr,
inGame = true)` loads only the pause-kind layouts, drops the FE hot keys and uses the pause fonts; the controllers
are in `ui/src/screens/pause.cpp`, the match side is `ui::MatchHost` (`PauseHost` in app/match_play.cpp). While a
screen is up the local sim is held (network: local pads send 0, the other machines keep playing), and so is the
match audio of a local game (`Mixer::pauseAll`: crowd, commentary and effects resume where they stopped when the screen
closes; network games play on under the menu, as their sim does).
The screens show the original pointer as the system cursor (`app/menu_cursor.cpp`: mouse.fsh "ptr0", stored
transposed, shown as an arrow; the front end uses fecursor.fsh "CRSR"; FE init 0x4868E0, in-game flag 0x65F96C); it is
hidden while the match plays.

- Opening (0x43CB40 → chooser 0x43CC24, `ui::pauseMenuScreen`): reason 1 ESC / pad pause → PMPAUSG (PMPAUST in
  training); 2 / 3 at half / full time (status 8 / 0x10 with the end-of-period sequence 0x20 done) → PMTIE for a
  level friendly after the second half, else PMFULL (match over) / PMHALF; 0x18 before a training drill (mode 1,
  0x62D4D8 == 0, 0x41BABE) → PMSCENE; 0x1C before a golden-goal match (mode 6, sets 0x62D4D8, 0x41BAD1) → PMGOLD.
  The sim mode 0x65EEC8 comes from the competition type through 0x52E280 (table 0x52E220, `makeMatchSetup`).
- Pause menu 0x426588 (PMPAUSG / PMPOSTG / PMQUIT / PMEXIT / PMPAUST / PMPOSTT): header 0x426ABC (mode title,
  team names, scores, flags, competition logo, INST disabled without a replay, CAMS disabled in drill 3);
  confirmations 0x427004 (PMOVER2, codes 0 exit 0x11C, 1 quit 0x111, 3 restart 0x116, 4 restart drill 0x118,
  5 restart training 0x119); a network client cannot restart (0x426984).
- Loop results 0x57C604 (0x41B480): 2 leave (result only once the match is over), 3 quit match (no result), 4 exit
  to Windows (`MatchPlayOptions::exitRequested`), 7 restart (new `MatchPlay`, 0x62D4D8 = 0).
- Statistics PMMATCH / PMHALF / PMFULL 0x4279B0 (0x427BF4 stats, 100 s auto return), PMSCORE / PMBOKSUM 0x427124
  (goal / card logs, clock 0x42784C, card icons 0x4278E4); PMCAMERA 0x42975C (current camera disabled; clients
  cannot change it); PMCNTRL 0x42B928 → FCONTROL; PMOPTION 0x42BA7C → FOPTION (port addition: a changed Weather row
  applies to a local match at once through `MatchPlay::setSurface`, the sim surface column 0x65EED4 plus a rebuilt
  scene; Random keeps the current weather, network games keep theirs); PMGOLD 0x4280C4 (target 1..10 →
  `world().opt.goldenGoalTarget`); PMSCENE 0x428AE8 (0x428B6C: LIN1 penalty shoot-out = drill 3, LIN2 free kicks 1,
  LIN3 corners 0, LIN4 training match 2) / PMNUMBER 0x42A96C / PMOBJEC1-2 0x428464 (drill block
  0x62BA78..0x62BA90, objectives wrapped by 0x42880C) → `SimRunner::startTrainingDrill` (0x46D420 + 0x46D570);
  PMTIE 0x42C650 (GOLD extra time, PENT next period 4, TIEG draw); PMSAVE 0x428F04 (slots 0..99, name edit,
  highlight header +4 name) from PMREPLAY.
- Team management PMTEAM1 / PMKICKRS / PMPOSIT / PMFORM1 / PMSTRAT / PMSUBS run the TM controllers; their
  `gotoScreen` targets go through the pm half of table 0x58654C (TMMENU → PMTEAM1 …).
- PMREPLAY (0x42A240) stays the app's `ReplayMenu`: speed buttons, play/stop, camera cycle, 1..9 cameras, BUT2 →
  PMSAVE, Esc / Back to the pause menu. Not reproduced: its gauge / camera-name widget updates (0x42A456), the
  orbit camera's mouse steering (0x42A6A0) and the gate 0x5B3758 on cameras 1, 3, 5.
- Differences: the exe freezes the last 3D frame into the BACK object (0x426F04 / 0x41AC2C / 0x42B4E0); the port
  keeps drawing the paused match under the overlay, composited with a transparent backdrop (`composite(…,
  transparent)`) so the screens' translucent boxes (PMPAUSG DRK1 / DRK2 colour 0x80000000) darken the match by half.
  The in-match TM screens edit the FE's team-management tables
  only: the ~40 in-game branches of the TM module (flag 0x586548: managed team = the side's record 0x65EF58 +
  side*0x134 via 0x48D562, live substitutions / tactics reload, pm*mes pop-ups 0x5865FC) need a sim API for human
  substitutions and tactics reload that does not exist yet. Chat / commentary screens PMCHAT / PMCOMM1-3
  (0x42AEF0 / 0x42AF90) are not wired (chat lines go to the log).
  Unused layouts (no exe reference): PMODSKER, PMODSKFL, PMORPLYS, PMOSURE, PMTMMES, PMVIEW; the second pmmatch
  registration (stub 0x4299CF → 0x4299F4) is dead (lookup 0x485F80 takes the last one, 0x4279B0 is live).

## Multiplayer

Local: every input device with a side (Controller Select: `MatchSetup::controllerSides`) becomes a
human controller, any number per side up to the sim's 20 slots (0x664C5C); controller c is the c-th such device
(0x466600 order, docs/reverse/NETWORK.md §7). Network: `--net-host` / `--net-join` run the same match
in lockstep over UDP (`MatchPlayOptions::net`; the windowed loop paces it with `net::Pacer`, the headless run with
`netAdvance`); see docs/NETWORK_PROTOCOL.md.
`test_net_match` / `net_two_process` (tests/net.cmake) cover 2v0 and 1v1 with virtual SDL gamepads,
in-process lockstep vs local equality, and two processes on loopback.

## End of match

When `SimRunner::tick()` reports full time, `resultOf` builds the `gameplay::MatchResult`: score
0x65E050, scorers / own goals / penalties (Goal/OwnGoal events, game seconds), cards, shoot-out
score (last ShootoutGoal/Miss event), extra time (a period of type 2 started), golden goal (match
ended by a goal in extra time). Player ids are FCDB ids. The front end calls
`gameplay::ingestResult` only for a finished match. A quit or a tick limit before full time returns no result:
the preview still reports the live score, but the fixture remains available to play. See
[played fixtures and deciders](GAME_MODES.md#played-fixtures-and-deciders) for the shoot-out score convention.

## Status (2026-11-26)

Verified: offscreen match screenshots (players animated on MOAI clips, ball in play, HUD clock/score,
controlled-player marker; a goal scored with scripted human input updates the scoreboard and restarts
from the centre), FE controller screen -> match -> back to MATCHSEL, window smoke under
`SDL_VIDEO_DRIVER=offscreen` (validation clean), render-rate independence, result ingestion.

Full time: `fifa99 --scene match --seed 0x1234 --match-ticks 0 --match-input pads.txt` (110 v 69,
4-minute halves, keyboard human scripted) plays both halves to full time (tick 18366, 0-5, 551 sim
events) and mixes the commentary/crowd to WAV; `test_matchplay` plays a full fixture match with a bound
human and ingests its result into the competition. The divide-by-zero once hit by the FE-launched friendly
Man Utd v Aston Villa (seed 0) in runFrames_545F54 is fixed: Team_convertTacticsIds caps the squad at the
exe's 22 records (0x65F044; docs/SIMULATION_STATUS.md item 28, simulation/src/team.cpp).

## Tests

`test_matchplay` (tests/matchplay.cmake, needs `-DF99_SIM_LINKS=ON`): synthetic World -> snapshot
mapping, setup mapping, result from events, `TickClock`; with F99_GAME_DIR: result ingestion into a
competition fixture, render-rate independence of a 1800-tick scripted match.
