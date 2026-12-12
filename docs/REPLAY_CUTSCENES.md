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
seq 4 step ≥ 3 → 0x14, `pollingTrigger`). Seq 4 now waits on the exact `SeqTrigger_busy` like the exe, so the
resume handler 0x4680EC only unpauses (it no longer cancels a pending 0x14 poll, a workaround from when the
busy query returned 0).

Fade-cut (ported, `MatchPlay::tick`/`step`/`finishCut`): triggers 0xC (first substitution), 0x21 / 0x24 (the
restart fast-forward, below) and 0x30 (cut-scene scripts) run the immediate handler 0x41BC50 (registered by
0x41BD54), which sets 0x57C64C = 1. After a tick that ran, MatchLoop 0x41B822 calls 0x41BC5C when 0x57C64C &&
!0x57C650 and tick mode 0x57C618 == 0 (play): it draws the current frame ([0x5B372C]), 0x404588(0) fades it out
(0x4051B4: 10 steps, grey 255 − k·255/9 when 0x404D48() == 0, then 3 black presents), 30 timer units (0x42E618
adds 3 per tick, so 10 sim ticks of MatchLoop_stepTick 0x41B8AC) run hidden, then either the auto replay
(0x436500() == 1 → 0x41B9CC, tick mode 3; a replay that starts during the hidden ticks is entered at the end)
or 0x404274(1, 7) (wait one tick, then 0x404550(7) → 0x4051B4 type 7: 10 brightening steps + 3 full presents)
and 0x41B628(0, 2) (tick mode 5: two dead ticks plus the change tick). Entering / leaving a replay waits 5 steps
(0x404274(5, 7), 0x41BB9D) before the fade-in.

Restart fast-forward (Sim_advance 0x454ED8, `sim::Sim_advance`): once a restart taker has waited 0x3C frames
(corner / free kick 0x53773C, throw-in 0x536F1F, goal kick 0x53833F) or a sequence's scene ends (seq 3/5/7/8/9/15/16),
0x454E3C sets 0x65F278 bit 0x40 (bit 0x80: skip). The next Sim_advance fires 0x24 when skipping (busy query
0x474A44; bit 0x100 = waiting; no ticked handler is registered for 0x24, so it never waits), then 0x21, runs
30-frame slices in the same tick until the bits clear (0x28 after each), then 0x22 and, when skipping, 0x25. The
players jump to their places in that one tick; 0x21 makes the fade-cut hide it. So a ball out for a corner shows
the out-of-play play, ~1 s later the frame after the jump fading out, black, and the fade-in on the set corner.

Timing: 0x4051B4's steps wait on no timer: each is a flip (0x6300B0) at the display rate, so 13 presents take
0.22 s at 60 Hz. The 100 Hz timer 0x41B704 keeps queueing ticks meanwhile; the hidden loop consumes that queue,
so the 10 hidden ticks end 1/3 s after the cut, and the ticks queued during the fade-in run afterwards in one
0x41B764 pass. The port assumes 60 Hz (two presents per 30 Hz tick, k = 2·ticks + (alpha ≥ 0.5)), runs the
hidden ticks under the fade-out, holds the sim during other fades and runs the held ticks after them (`owed_`).
Lockstep net play leaves the cut out (`replayEnabled_` false: its presents would cost lockstep frames; the sim is
unaffected because hidden ticks are ordinary sim ticks). `test_replay_match` traces the first cut of a default
match (trigger 0x30 at tick 279, sim frame 558; read at alpha 0): greys 255, 199, 142, 85, 29, 0, 0 under 10
hidden ticks, one dead tick, greys 0, 56 … 226, 255, 255 with the sim held, then the dead tick, the change
tick and 5 sim ticks in one tick; it also logs every cut and its trigger (a longer run: 0x21 at a corner,
restart type 2, and at a goal kick).

Camera director triggers (0, 0x14..0x20, 0x25, 0x26, 0x2D, 0x2E) reach `MatchCamera::onTrigger` through
`World::triggerHook`; see `docs/reverse/MATCH_CAMERAS.md` §3b.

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
* The sim does not advance during a replay, so the replay leaves the play untouched. It is not invisible to the
  commentary: the start 0x41B9CC says 0x201 (0x4809D0), whose rule check 0x5044CC draws the commentary rand
  0x49715C, so later commentary choices differ from a run without replays, as in the exe (`test_replay_match`:
  identical state but for the commentary block and its rand after the same number of sim frames with and without
  replays; two runs with replays identical).

Transition 0x40422C (callback 0x41B9CC / 0x41BA00, type 0) → 0x404588 → 0x4051B4: the last frame is captured
in 128-pixel tiles (0x404C00) and redrawn (0x404F70) modulated by grey 0xFF − (k·0xFF/9) for k = 0..9, then three
black presents, then the callback runs (13 presents). `MatchPlay::startWipe` draws it as a black overlay over
the frozen frame; like the exe, which blocks its loop for the 13 presents, `MatchPlay::tick` runs no sim or replay
tick while the fade plays (60 Hz presents as above, headless runs too) and runs the held ticks after it. Not
reproduced: the replay-only HUD changes. Network play disables replay (`setReplayEnabled`), because lockstep needs
every tick to advance the sim.

Only goals get an auto replay: 0x436490 is the only arming code (id 2, fired by the goal sequences 0x472CA9 /
0x471925 / 0x474029), 0x2A (end of the goal / shoot-out scene, 0x472D8D / 0x4728E6) only requests while armed,
and the only other writers of type 0x62C751 are the replay end 0x41BA03 and highlight playback (0x4368FB, type 3).
Near misses (seq 15 0x472A08), woodwork, saves and corners fire none of 1 / 2 / 9 / 0x2A to it.

## User replay and highlights (pause menu)

* Pause screen `pmpausg` (handler 0x426588) INST → 0x43D5F8(3), screen `pmreplay` (handler 0x42A240: entry
  msg 2 → 0x42A403, tick 9 → 0x42A456, button 0x12 → 0x42A517, keys 0x11 via table 0x42A218: Esc exits,
  1..9 select CAM1..8 / orbit). The match loop plays the replay while the screen is `pmreplay` (0x41B764).
  Buttons: BUT3 / BUT4 / BUT6 / BUT7 speed 0x30000 / 0x8000 / −0x8000 / −0x30000 while held, BUT5 toggles
  play/stop 0x10000, LAR1 / RAR1 cycle the camera mod 9, BUT1 back to the pause menu, BUT2 save (`pmsave`).
  Camera selection `Replay_setCamera` 0x42A1C0 (0x57D880 = CAM1..8 or 8 = orbit `OrbitCam_update` 0x48D18C).
  Native: `PauseMenu::Choice::Replay` → `ReplayMenu` in `app/match_play.cpp`, driving
  `MatchPlay::startUserReplay/setReplaySpeed/setReplayCamera/stopUserReplay`. Not reproduced: the 0x5B3758
  gate on cameras 1/3/5, orbit mouse steering 0x42A6A0, the widget highlight updates, and `pmsave`'s name/slot
  entry (BUT2 saves to the first free slot with an empty name).
* `Highlight_save` (0x4369EC): 8-dword header (+0x10 option byte [0x633028] >> 24, +0x14/+0x16 profile words
  0x66C646, +0x18/+0x1A team ids, +0x1C 'FIFA' 0x46494641), CRC-16 0x4994D0 (table 0x586888, CRC-16/ARC with
  initial 0xFBEA) at +0x20 over [+0x24, +0x10AFC), the ring block 0x44DC3C / 0x44DEEC at +0x24 (u32 n, latest
  0x2F4 record, n delta entries, ≤ 0x10000 bytes, zero-padded), the 0xAB8-byte match block at +0x10024. Load
  `Highlight_load` (0x436788): `user\replay%02.2d.sav` (0x56DD3C), magic and checksum checked, plays as type 3 (0x44DAB0 with
  a block, 0x44E1C8). Native: `presentation::highlight::{encode, decode, checksum}`,
  `ReplayBuffer::exportBlock/startBlock`, `ReplayDirector::startLoaded`; `MatchPlay::saveHighlight(slot)`,
  `loadHighlight(slot)`, `playHighlight(file)`, `highlightPath(slot)` (`<data dir>/user/replayNN.sav`).
* `Highlight_captureMatch` (0x402FEC) writes `highlightMatch` (0x5A3328). Each team (+t × 0x530)
  has a list count at +4. For each slot (+0xCC + k × 0x44), the keeper flag is 1 for formation
  slot zero (0x40309D..0x4030B2); the expanded player follows at +4 (0x403093, 0x4030C8).
  `Player_expandFcdb` (0x5202B0) stores shirt number at player +0x26 (0x520612) and skin tone at
  +0x0B (0x52061E). Native saves preserve these fields, counts, pitch, scores (+0xA88/+0xA8C)
  and elapsed period seconds (+0xA90). Other player fields, team record, kit and stadium words
  remain zero. Older native files with empty player records use the header teams' starting line-ups.
  The saved seconds use the playback setup's period and duration; the block does not establish
  the original period or half length.
* LOADHIGH playback: `loadHighlight(slot)` → construct a `MatchPlay` for the teams in header +0x18/+0x1A,
  `setReplayEnabled(true)`, `playHighlight(file)`, then `tick()` while `replaying()`. The first snapshot
  comes from the recording, not the new match. Playback positions run 1..n, so the oldest exported
  frame is not shown (as in `Replay_stepBack` 0x44D744); a lone record is shown once.
  **Native viewer policy:** start at one record per 30 Hz tick, allow speed and camera changes,
  keep the last picture through the exit tick, and never advance the match. This does not assert
  original menu parity. `Replay_advance` (0x436578) sets `replayStatus` (0x62C752) on any nonzero
  step result, including a fractional step without a whole record. LOADHIGH uses the actual buffer
  position for completion, so slow playback does not end early. Instant replay still starts paused.

## Cut-scenes (AISCRIPT.VIV, ported)

Format and opcodes: docs/formats/AISCRIPT.md. The engine 0x462000–0x4655C4 is ported in
`simulation/src/aiscript.cpp` (`f99/sim/aiscript.hpp`): `Script_initEngine` 0x464344, `Script_loadAll` 0x40A240,
`CutScene_playForEvent` 0x4643F0 (event 6 goal, 0xA booking, 0xC kick-off → masks 0x10 / 0x60 / 0xB0, 0x14 /
0x15 half-time / full-time; needs ≥ 6 players per side), `Script_pickForCategory` 0x4628FC, `Script_start`
0x464CD4, `Script_tick` 0x463DD4 (state 0x6633D8: 1 idle, 2 start, 4 running, 8 playing; 60 Hz clock 0x663308),
the per-actor runner 0x463F58 called from Sim_frame through 0x462824 (instead of Players_animate while
0x6633D8 & 8), event executors (sound 0x463004 → `EventType::ScriptSound`, camera 0x46312C →
`World::scriptCam`, actor 0x4637B0 → `Anim_playScripted` with script anims id ≥ 0x1C4 registered by 0x4CC810,
ball 0x463D10), `CutScene_isReady` 0x46520C, `CutScene_playerReady` 0x465294, `CutScene_pickEndScript` 0x46549C,
and the exact `SeqTrigger_busy` 0x474A44. Ids 0xA, 0xD and 0x15 play even with Cinemas (rules 0x40) off, as in
the exe. Camera events drive camera mode 25 (`presentation::ScriptCam`, update 0x4E821C, starters
0x4E7EAC..0x4E81DC; trigger 0x2D begins, 0x2E / 0x25 end; shortcut: no 0x4E9954 smoothing).

## Tests

* `test_replay` (no game data): record codec, delta codec round trip, ring wrap/drop, pause → jump flag,
  trigger handlers, auto replay length and the tick-mode switch.
* `test_replay_match` (F99_GAME_DIR): two runs record identical streams; the ring rewound from the newest to the
  oldest record and played forward again decodes every record byte-identical; an auto replay after a goal
  plays and leaves the sim state hash unchanged (seed 0x4242: auto replay of 216 records at tick 1978, with the
  fade-cuts in place), and the first fade-cut follows the exe's sequence (above).
* `test_highlight` (no game data): CRC value, block export from a wrapped ring, file encode/decode, rejected
  corrupt checksum / missing magic / truncated delta, type-3 playback through the last record at normal
  and half speed, skip and single-picture reels. `test_replay_match` also checks saved and legacy
  line-ups, both goalkeepers, scoreboard and a bounded exit with the complete world hash unchanged.
* `test_aiscript` (F99_GAME_DIR): all 139 scripts parse, every clip resolves in MOAI, two runs with Cinemas on
  play the same scenes with the same state hash.
* Screenshots: `fifa99 --scene match --seed 0x4242 --match-ticks 1400 --match-shots 1000,1060,1100,1335
  --screenshot r.png` (goal celebration scene with the script camera at 1000/1060, auto replay at 1100,
  kick-off at 1335; viewed); `--match-ticks 260 --match-shots 40,120,250` shows the walk-out intro scene.
  The ticks move whenever the simulation changes; the log line `replay: auto replay` gives it.
