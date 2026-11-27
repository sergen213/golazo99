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
`stateHash`). Shortcut: a backlog above 15 ticks is dropped (the exe's catch-up rule is not traced).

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
0x41AF54), ESC or the pad pause bit 0x2000: pause menu `DATA/BEART/PMPAUSG` (original layout, mouse
or arrows + Enter): Resume Match, Instant Replay, Quit Match / Exit to Windows (quit returns no result).
Instant Replay opens `PMREPLAY`: speed buttons, play/stop, camera cycle, 1..9 cameras, save highlight (first
free `user/replayNN.sav`), Esc / Back to the pause menu. The other pause entries (camera/controller select,
team management, options, statistics, restart) and the mode title text are not wired. Auto replay after a
goal (options +0x25, local matches only): a 13-frame fade (0x4051B4) on entry and exit; ESC / the pad pause
bit skip it (0x41BB49), F1..F8 are ignored while it plays. Cut-scenes (AISCRIPT engine, camera mode 25)
play at restarts, goals, bookings, half-time and full-time (docs/REPLAY_CUTSCENES.md).

## Multiplayer

Local: every input device with a side (Controller Select: `MatchSetup::controllerSides`) becomes a
human controller, any number per side up to the sim's 20 slots (0x664C5C); controller c is the c-th such device
(0x466600 order, docs/reverse/NETWORK.md §7). Network: `--net-host` / `--net-join` run the same match
in lockstep over UDP (`MatchPlayOptions::net`, `netAdvance`); see docs/NETWORK_PROTOCOL.md.
`test_net_match` / `net_two_process` (tests/net.cmake) cover 2v0 and 1v1 with virtual SDL gamepads,
in-process lockstep vs local equality, and two processes on loopback.

## End of match

When `SimRunner::tick()` reports full time, `resultOf` builds the `gameplay::MatchResult`: score
0x65E050, scorers / own goals / penalties (Goal/OwnGoal events, game seconds), cards, shoot-out
score (last ShootoutGoal/Miss event), extra time (a period of type 2 started), golden goal (match
ended by a goal in extra time). Player ids are FCDB ids. The front end calls
`gameplay::ingestResult` and `ui::FrontEnd::matchFinished`.

## Status (2026-11-26)

Verified: offscreen match screenshots (players animated on MOAI clips, ball in play, HUD clock/score,
controlled-player marker; a goal scored with scripted human input updates the scoreboard and restarts
from the centre), FE controller screen -> match -> back to MATCHSEL, window smoke under
`SDL_VIDEO_DRIVER=offscreen` (validation clean), render-rate independence, result ingestion.

Full time: `fifa99 --scene match --seed 0x1234 --match-ticks 0 --match-input pads.txt` (110 v 69,
4-minute halves, keyboard human scripted) plays both halves to full time (tick 18366, 0-5, 551 sim
events) and mixes the commentary/crowd to WAV; `test_matchplay` plays a full fixture match with a bound
human and ingests its result into the competition. Open: the FE-launched friendly Man Utd v Aston Villa
(seed 0) hits a divide-by-zero in the sim's pass evaluation (team_ai_ball.cpp runFrames_545F54),
reported to the sim owners.

## Tests

`test_matchplay` (tests/matchplay.cmake, needs `-DF99_SIM_LINKS=ON`): synthetic World -> snapshot
mapping, setup mapping, result from events, `TickClock`; with F99_GAME_DIR: result ingestion into a
competition fixture, render-rate independence of a 1800-tick scripted match.
