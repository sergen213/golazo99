# Instant replay, highlights, cut-scenes

Static RE of `FIFA99.EXE` (addresses are the exe's). Code: `presentation/{include/f99/presentation,src}/replay.*`
(record, ring buffer, director), `app/replay_record.*` (World -> record), `app/match_play.cpp` (`MatchPlay::tick`).

## Per-tick record (FUN_004688CC, 0x2F4 bytes, zeroed by 0x44BEC4 first)

| offset | content |
|---|---|
| 0x000 / 0x108 / 0x210 | anim blocks (0x18 bytes each, FUN_00504730 on player+0x74 = newest anim instance): team 0 list, team 1 list, referee |
| 0x228 / 0x280 / 0x2D8 | position blocks (8 bytes: i16 x, y, z, animFacing player+0xC8), same order |
| 0x2E0 | ball i16 x, y, z, roll 0x6691DC, heading 0x6691E0 |
| 0x2EA | u16 counts: team 0 \| team 1 << 4 \| out kind 0x669200 << 8 \| net kind 0x669204 << 12 |
| 0x2EC | i32 frame 0x65F1D4 (negated for the first record after a recording break) |

Anim block: dword 0 = mirror bit 0, weight bits 1–7 (0x20 = single clip), clip bits 8–19 (name record +0x0A),
time >> 6 in bits 20–31; +4 low 14 bits angle, bits 14–15 kind (1 single, 2 blended pair); +6 foot flags
(FUN_00460818); +8 / +0x14 head yaw / pitch (pair: lerp by 1 − weight, rounding fixmul); +0xC / +0x10 partner
word / angle. Absent players use the zero block 0x58E960. `snapshotOfRecord` = FUN_00468370: positions of the
current record interpolated toward the next by the playback fraction 0x57F5E4 (only while replaying, both
frames ≥ 0, alpha ≠ 0); anim words and ball roll/heading from the current record.

Live play keeps the native interpolated `snapshotOf` path (the exe also renders the newest record during play).

## Ring buffer (0x44D470 .., 64 KiB from Match_run 0x40A715)

* Delta codec 0x44DFDC / 0x44E0A0: entry = BE u16 length, 0x5E flag bytes (2 bits per short: 00 same, 01 i8,
  10 BE i16, first short in the top bits), deltas `cur − prev` from +0x60. Guard 0x354 bytes.
* Recording 0x44DD44 after every `Sim_advance` (MatchLoop_stepTick 0x41B8AC): double-buffered records, encode,
  wrap when the write offset passes the limit, drop the oldest entries. Pause/resume 0x44DE58 (the next record's
  frame is negated: playback raises the jump flag 0x57F5E8 bit 1, the camera snaps). Reset 0x44D610.
* Playback: start 0x44DAB0 (delta pointer table, camera flags 0x589C50 |= 0x400040), stop 0x44DBC8
  (|= 0x400002), step back 0x44D744, step forward 0x44D8C4, frame count 0x44D73C.
* Length is data dependent: ~211–440 records (7–15 s) in real matches, 229 for random test data.

## Triggers and the recorder (presentation trigger PTR 0x581BB0 = 0x474D40)

The sim fires presentation trigger ids (`sim::EventType::Trigger`, `SeqTrigger_fire` in rules.cpp at the exe
call sites: Match_onEvent 0x470FF3 / 0x471500, shoot-out 0x47178D / 0x471925 / 0x47198C, seq 9 0x47248C,
seq 8 0x4728E6, seq 7 0x472CA9 / 0x472D8D, seq 4 0x47304C, seq 5 0x473460 / 0x47351C / 0x4736B2, seq 6
0x47379A, kick-off/throw states 0x5363AD / 0x5365EA / 0x5371D3 / 0x537A15 / 0x5386A0 / 0x536AE5).
Immediate handler table 0x66805C (0x474B04); ticked table 0x667730 (0x474C20) runs only inside busy polls
(PTR 0x581BB4 = 0x474A44) with EDX = 0x65F1D8 − stamp. Recorder handlers 0x468154:

| id | action |
|---|---|
| 0, 0x19, 0x1D | resume 0x4680EC |
| 1, 4, 9, 0x1E, 0x2F | pause 0x4680E0 |
| 2 (goal) | ticked 0x4680F4: busy until 0x5A frames, then pause |
| 0x14 (kick-off) | ticked 0x46810C: reset if restart type 0x65F230 == 6 outside game modes 1/3; busy < 0x14; then length counter 0x57F5E0 = 0 and pause |
| 7, 0xF | reset 0x44D610 |

Port: the busy polls are evaluated at the end of the tick from the running sequence (seq 7 step ≥ 1 → 2,
seq 4 step ≥ 3 → 0x14, `pollingTrigger`). The port's seq 4 does not wait on `SeqTrigger_busy` (it returns 0),
so a resume trigger cancels a pending 0x14 poll.

## Auto replay (0x436490, registered by 0x436710 for ids 1, 2, 9, 0x2A)

Ignored in game mode 1. Ids 1 / 9 disarm; 2 arms with length 0x44DECC (= counter << 16: the clamp at
0x7FFF0000 never applies, exe bug kept); 0x2A with armed and option +0x25 (0x63300F, auto replay) requests type
0x62C751 = 1. Control block 0x62C750: active, type, status 0x62C752, armed 0x62C753, speed 0x62C758, auto length
0x62C75C, length 0x62C760, position 0x62C764; start 0x4365F8, advance 0x436578, stop 0x436698.

MatchLoop_selectMode 0x41BA40 / MatchLoop_stepTick:
* mode 0 (play): type 1 → transition, callback 0x41B9CC: save the camera (0x436D00), camera mode 0 = Tele
  (0x436B38(0)), speed 1.0, start. The tick switches 0 → 3 → 2 (two ticks with neither sim nor replay step).
* mode 2 (auto): one record per tick (0x436578(0x10000)), camera ticked with the replay frame delta
  (0x468D54 / 0x544630 → 0x6A3AD4), snap on the jump flag. Ends at the clip's end (status 1) or when the pause
  event arrives (0x41BB49: 0x460E44(0xD) == 1 — Esc / Start skip the replay instead of pausing; 0x41AF54 with the
  pause and camera keys is not run while the request is set) → 0x41BA00: type 0, speed 0, stop, camera restored
  (0x436D5C); 2 → 3 → 0, again two dead ticks.
* The sim does not advance during a replay, so the replay is transparent to the match state
  (`test_replay_match`: identical `stateHash` after the same number of sim frames with and without replays).

Not reproduced: the ~13-frame tiled transition wipe 0x4051B4 / 0x404F70 drawn during the switch ticks (the
native switch is a cut), and the replay-only HUD changes. Network play disables replay (`setReplayEnabled`),
because lockstep needs every tick to advance the sim.

## User replay and highlights (pause menu, not wired)

* Pause screen `pmpausg` INST → `pmreplay` (0x426588), BUT2 → `pmsave` (0x42A240). Camera selection
  `Replay_setCamera` 0x42A1C0 (0x57D880 = CAM1..8 or 8 = orbit `OrbitCam_update` 0x48D18C). Type 0 replays run
  in tick mode 1 at the user speed (`ReplayDirector::startUser/setSpeed/stopUser`, tested in `test_replay`); the
  `pmreplay` control logic is not traced, so the pause menu's Instant Replay entry is not wired.
* Highlight save FUN_004369EC: 8-dword header from the caller, the ring's frames via 0x44DC3C, checksum
  0x4994D0 at +0x20, written by 0x42EDD4 ("replaysave"). Load FUN_00436788: `user\replay%02.2d.sav`
  (0x56DD3C, "%sreplay%02.2d.sav"), magic 'FIFA' 0x46494641 at +0x1C, checksum at +0x20, data at +0x24, plays
  as type 3. Version string "$FIFAVER$REPLAYV14-2-2". Not implemented: there is no native `pmreplay`/`pmsave`
  screen to reach it.

## Cut-scenes (AISCRIPT.VIV, not implemented)

`DATA/CMN/AI/AISCRIPT.VIV`: `sctable.sti` (u32 count + 139 × 0x30 records, `Script_copyTable` 0x462114) and
`*.sci` scripts (`Script_register` 0x4625E0: id → category ((id & 0xFF0) >> 4) − 1, 0xBC-byte category slots at
0x663B88, version u16 0x44 at +0xC, section pointers +0x1C..+0x34 from counts +0x10..+0x1A). Engine
0x462000–0x4655C4: `Script_initEngine` 0x464344, `CutScene_playForEvent` 0x4643F0 (event 6 goal, 0xA booking,
0xC kick-off → masks 0x10 / 0x60 / 0xB0, 0x14 / 0x15 half-time / full-time; needs ≥ 6 players per side),
`Script_pickForCategory` 0x4628FC (random, win/lose filter header +4 flags 0x40/0x80), `Script_start`
0x464CD4 (anchor/mirroring 0x6633CC..D4 per category), `Script_tick` 0x463DD4 (state 0x6633D8: 1 idle,
2 start, 4 running, 8 playing; 60 Hz script clock 0x663308), per-frame event runner 0x463F58 (sound
`Script_execSoundEvent` 0x463004, camera `Script_execCameraEvent` 0x46312C, actor `Script_execActorEvent`
0x4637B0, ball 0x463D10), `CutScene_isReady` 0x46520C (polled by seqs 3/5/7/8/9/0xF). Actor events drive
players through `Anim_playScriptSequence` 0x4CDB70; camera events drive camera mode 25 (ScriptCam 0x4E821C,
docs/reverse/MATCH_CAMERAS.md). Everything is gated by rules bit 0x40 (options +0x2C Cinemas). Status: RE only.
The port models the engine with no script loaded (DAT_006648BC == 0: `CutScene_isReady` /
`CutScene_playerReady` in rules.cpp report ready unless 0x6633D8 & 2), so restarts proceed without the
scripted scenes and camera even with Cinemas on.
Sim_frame 0x4550C0 calls the per-frame runner 0x462824 (call at 0x455378, → 0x463F58 per scripted actor);
`Script_tick` runs from the same frame loop.

## Tests

* `test_replay` (no game data): record codec, delta codec round trip, ring wrap/drop, pause → jump flag,
  trigger handlers, auto replay length and the tick-mode switch.
* `test_replay_match` (F99_GAME_DIR): two runs record identical streams; the ring rewound from the newest to the
  oldest record and played forward again decodes every record byte-identical; an auto replay after a goal
  plays and leaves the sim state hash unchanged.
* Screenshots: `fifa99 --scene match --match-ticks 8950 --match-shots 8640,8690,8696,8750,8820,8890,8920
  --screenshot r.png` (sim of 2026-11-27: goal, auto replay of 219 records from tick 8691, back to the kick-off
  by 8920; viewed). The tick moves whenever the simulation changes; the log line `replay: auto replay` gives it.
