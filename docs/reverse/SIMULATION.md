# Match simulation core (FIFA99.EXE v1.1)

Basis for the native reconstruction of the match. All addresses are VAs in the v1.1 exe; names are in
`reverse/ghidra/names.csv`. Excerpts are cleaned from Ghidra output **and** disassembly (the Watcom
register convention hides arguments in the decompiler, see [EXECUTABLE.md](EXECUTABLE.md)). Exact
constants were read from instruction immediates or DGROUP. Detailed working notes:
`/mnt/2nd4TB/FIFA99/generated/exe/findings/SimCore.md` and `GameplayAI.md` (outside the repo).

Confidence: **confirmed** / **strong** / **hypothesis**.

## 1. Numeric model (confirmed)

- All simulation state is **16.16 fixed point** (`int32`). Products use `fx(a,b) = (int64)a*b >> 16`
  rounded half-up (the code adds bit 15 of the low word). A faithful port must reproduce this, not
  substitute floats.
- Coordinates: **x across the pitch** (touchlines at ±W/2), **y up** (ground y = 0), **z along the pitch**
  (goal lines at ±L/2). Team side 1 mirrors x and z.
- Angles: 1024 per full turn (`& 0x3FF`, stored ±0x200).
- Distance metric used by AI/movement: `|dx| + |dz| − min(|dx|,|dz|)/2` (`Math_octDistance` 0x4BADD4).
- Unit (strong hypothesis): **1 unit = 1/16 ft** (19.05 mm). Every pitch marking is exact at this scale
  (2112 = 44 yd, 864 = 18 yd, 960 = 20 yd, 288 = 6 yd, 576 = 12 yd).

## 2. Timing and fixed timestep (confirmed)

```
inittimer(100) 0x45D510            100 Hz multimedia timer (timeSetEvent one-shot, self re-arming in
  Timer_mmCallback 0x45D340         0x45D340 with 16.16 ms drift correction), wakes Timer_threadProc 0x45D170
    -> callback list 0x65FA30[8] -> MatchLoop_tickTimerCallback 0x41B704 (installed by 0x41AED0 via addtimer)
Match_run 0x40A664
  per period: Match_startPeriod 0x454B14 ... MatchLoop_runPeriod 0x41B480
    loop: MatchLoop_runPendingTicks 0x41B764 -> MatchLoop_stepTick 0x41B8AC(dt=0x20000)
            -> Sim_advance 0x454ED8(simDt, clockDt, 60) -> Sim_dispatchTimeSlice 0x4DFED4(cap 0x60000)
            -> Sim_frame 0x4550C0
          then render once (0x403F90)
```

`MatchLoop_tickTimerCallback` (disassembly 0x41B704–0x41B762; addresses in
[globals.csv](../../reverse/ghidra/globals.csv)). The names describe observed roles, not debug symbols.
Zword and Ghidra agree on the pause gate, accumulator and pending counter. For Zword only, the
analysis copy uses the raw size of the Watcom `AUTO` section as its virtual size (the original
header has zero). No code or data bytes changed; use the unmodified executable for oracle runs.

```c
void MatchLoop_tickTimerCallback(void) {  // 100 Hz, timer thread
  if (tickTimerPaused) return;
  tickAccumulator += gameTicksPerSecond;
  if (tickAccumulator >= 100) {
    tickAccumulator -= 100;
    if (!NetGame_dispatch(0x10, 0)) PadFrame_dispatch(2, 0, 0);
    pendingGameTicks++;
    lastGameTickMs = Sys_getTickCount();
  }
}
```

- **30 game ticks per second**, each advancing the simulation by `dt = 0x3C0000 / 30 = 0x20000`, i.e.
  **2 frames of 1/60 s** in 16.16. Ball integration, the clock and AI all count **60 Hz frames**.
- **Rendering is decoupled**: all pending ticks are simulated, then one frame is drawn (frame skipping on
  slow machines). One time slice is capped at 6 frames (`0x60000`). The renderer gets an interpolation value
  `(now − lastTickMs) · 0x3C0000 / 1000` (frames since last tick, 16.16) in `DAT_0057c620` (strong).
- Network play is lockstep: `FUN_0042e618` can stall the pending-tick loop (strong).
- **Game speed** `DAT_0065eed0` (0..4, from the settings block) scales only the simulation dt in
  `Sim_advance`: `dt += dt >> ((4 − speed) · 2)` → +1/64, +1/16, +1/4, +100 %; the clock dt is not scaled,
  so the match clock stays real-time (confirmed by code; menu labels unverified).

Native port: run a fixed 60 Hz simulation step pair (2 frames per 30 Hz tick, or one 1/60 s step with the
same integer arithmetic) driven by an accumulator; render with interpolation.

## 3. Per-frame order — `Sim_frame` 0x4550C0 (confirmed)

```c
void Sim_frame(int simDt /*EAX*/, int clockDt /*EDX*/) {
  Sim_accumulateTotalFrames(simDt);
  DAT_0065f1e4 += simDt;  DAT_0065f1f4 += clockDt;
  int frames = DAT_0065f1e4 >> 16;  if (!frames) return;
  DAT_0065f1f0 = DAT_0065f1f4 >> 16; DAT_0065f1f4 &= 0xffff;   // clock frames this step
  DAT_0065f1e0 = frames;             DAT_0065f1e4 &= 0xffff;   // sim frames this step
  ...
  Input_updateControllers();   // 0x466D40
  FUN_0044c00c();
  Script_tick();               // 0x463DD4 cut-scene scripts
  Ball_update();               // 0x476A80
  Match_updateRules();         // 0x46F878 clock, ball out, restart sequences
  Team_updateSupportTargets(0); Team_updateSupportTargets(1);   // 0x453B5C
  FUN_00455730();
  every 30 frames: Team_autoMentality();                     // 0x451860
  Team_updateTactics(a); Team_updateTactics(b);               // 0x4536A8, order alternates (0x65F23C)
  FUN_00453a58(); FUN_00453e58(); FUN_004d02ac(); FUN_004560d8(); FUN_0046a7dc();
}
```

## 4. Ball physics

### 4.1 Model (confirmed)

The ball is not integrated in place. A kick (`Ball_kick` 0x475430) seeds an integrator;
`Ball_integrateTrajectory` 0x4761A4 precomputes up to **180 future frames** into a ring buffer (up to 8
frames per sim frame) and `Ball_consumeTrajectory` 0x47576C pops one entry per frame. The AI reads the
ring as an exact forecast of the ball path. Ball object base **0x668430**; integer position (the most
referenced ball globals) at **0x669148/0x66914C/0x669150**; radius **5** at 0x6691D4.

Ring entry (16 bytes): x, y, z (16.16), u32 flags — 0x40 ground contact, 0x10 out of pitch, 0x30 goal,
0x80 in penalty box, 0x100 in goal area, 0x400/0x800 crossed height 142/85, 0x200 descending,
0x02000000 apex, 0x04000000 rolling (strong for flag meanings).

### 4.2 Constants (exact)

| Value (16.16) | Real | Meaning | Where |
|---|---|---|---|
| `0x2F5C` | 0.185 u/frame² | gravity on vy (≈ 41.6 ft/s² ≈ 1.3 g at 1/16 ft) | 0x4761A4 |
| `0xEB` | v −= v·0.003586 /frame | air drag, all three axes, airborne only | 0x4761A4 |
| `10000` | curve gain: vx += fx(s,vz)·10000>>16, vz −= fx(s,vx)·10000>>16 | spin (Magnus-like); 320000 with fun-mode bit `DAT_0065ef55 & 4` | 0x4761A4 |
| `0xF9DB` | 0.976 /frame | spin decay | 0x4761A4 |
| table 0x581CBC | 0.62 | vertical restitution on ground bounce | `Ball_setSurface` 0x474DC0 |
| table 0x581CE4 | 0.73 | horizontal velocity kept on bounce | 0x474DC0 |
| table 0x581D0C | 0.98 /frame | rolling friction factor | 0x474DC0 |
| `0xC000` | 0.75 u/frame | bounce stops when post-bounce vy < 0.75 | `Ball_collideStep` 0x48407C |
| `0x1999`, `0x28F3D71` | 0.1 and v² ≈ 0.01 | rolling stop thresholds | 0x4761A4 |
| `0xC000`, `0x8000` | 0.75, 0.5 | crossbar hit: vx kept ×0.75, normal component ×0.5 | `Ball_bounceCrossbar` 0x4820F8 |
| 8 | units | post/crossbar collision radius (6/2 + ball radius 5) | 0x4821EC / 0x482290 |
| `0x60000`, `0x50000`, `0x78000` | | net damping factors | `Ball_resolveCollision` 0x4832EC |
| 180 (`0xB4`) | frames | trajectory ring length (3 s) | 0x475430, 0x4761A4, 0x47576C |

Surface tables (indexed `[DAT_0065eed8][DAT_0065eed4]`, row 0/1 × column 0..4; row 0 is uniform):

| table | row 0 | row 1 col 0..4 |
|---|---|---|
| restitution 0x581CBC | 0.62 | 0.60 0.65 0.50 0.25 0.55 |
| bounce retention 0x581CE4 | 0.73 | 0.72 0.80 0.70 0.90 0.75 |
| roll factor 0x581D0C | 0.98 | 0.98 0.98 0.96 0.95 0.97 |

`DAT_0065eed4` comes from settings byte +0x2D (0..4, 5 = random) and `DAT_0065eed8` is 0/1; reading them
as pitch condition/weather and "conditions enabled" is a hypothesis.

### 4.3 Integrator — `Ball_integrateTrajectory` 0x4761A4 (cleaned)

```c
n = min(n, T->free);
for (k = 0; k < n; k++) {
  idx = (idx + 1) % 180;  e = &T->ring[idx];  e->flags = 0;
  T->prev = T->pos;  T->pos += T->vel;                  // per frame
  Ball_collideStep(B, T, e);                            // ground, posts, bar, net, lines
  if (T->pos.y == 0 && T->vel.y == 0) {                 // on the ground
    if (T->vel.x || T->vel.z) {
      e->flags |= 0x04000000;                           // rolling
      T->vel.x = fx(T->vel.x, B->rollFric);  T->vel.z = fx(T->vel.z, B->rollFric);
      if (|vx| < 0x1999 && |vz| < 0x1999 && vx*vx + vz*vz < 0x28F3D71) vx = vz = 0;
    }
  } else {                                              // airborne
    vx -= fx(vx, 0xEB); vy -= fx(vy, 0xEB); vz -= fx(vz, 0xEB);
    if (s) { vx += fx(fx(s, vz), 10000); vz -= fx(fx(s, vx), 10000); s = fx(s, 0xF9DB); }
    vy -= 0x2F5C;                                       // gravity
  }
  if (vy <= 0) { e->flags |= 0x200; /* apex bookkeeping when vy turned negative */ }
  e->pos = T->pos;  T->step++;
}
```

Ground bounce in `Ball_collideStep` 0x48407C:

```c
if (T->pos.y < 0) {
  e->flags |= 0x40;  T->pos.y = 0;
  T->vel.y = -fx(T->vel.y, B->restitution);     // 0.62
  T->vel.x =  fx(T->vel.x, B->bounceRetain);    // 0.73
  T->vel.z =  fx(T->vel.z, B->bounceRetain);
  if (T->vel.y < 0xC000) T->vel.y = 0;
}
```

The goal frame is tested only near the goal mouth: posts are vertical cylinders, the crossbar a horizontal
cylinder, each of radius 8; the hit tests return the earliest time of impact within the step (16.16
fraction) and `Ball_resolveCollision` repositions and reflects the ball (strong for the reflection details).
Out of pitch: `|z| > L/2 + r` or `|x| > W/2 + r`.

## 5. Pitch geometry — `Pitch_setDimensions` 0x455930 (confirmed)

Size index `DAT_0065eee4`:

| idx | width W (x) | length L (z) | yards |
|---|---|---|---|
| 0 | 4080 | 5664 | 85 × 118 |
| 1 | 3840 | 5376 | 80 × 112 |
| 2 (default, also 4) | 3648 | 5088 | 76 × 106 |
| 3 | 3600 | 4800 | 75 × 100 |

Fixed: penalty area 2112 × 864, goal area 960 × 288, penalty spot 576 from the goal line, goal mouth used
by ball collision **456 wide (half width `DAT_0065f37c` = 228) × 152 high** (`DAT_0065f344`,
`DAT_0065f340`), post/bar thickness 6. `DAT_0065f358` = 384 (exactly 8 yd = the real goal width) is read by
rendering/AI code (0x402FEC, 0x470C80, 0x4BCDE0); hypothesis: visual goal or net width — the collision goal is
1.1875× a real 24 × 8 ft goal.

## 6. Match clock (confirmed)

- Period table at 0x65DFB8, 6 × 16 bytes `{type, durationSeconds, flag, kickoffSide}` built by
  `Match_buildPeriodTable` 0x454888: two halves of `halfLen·60` s, two extra-time periods of `halfLen·20`
  s, a penalty shoot-out (type 3); special modes: golden goal (type 4), practice (3000 s). Kick-off side of
  the first period is random, then alternates.
- **Half length** `DAT_0065eee0` in real minutes, from settings byte +0x23 via `Options_applyHalfLength`
  0x44E330: index 0..6 → **4, 6, 8, 10, 20, 45, 120** (UI labels unverified).
- `MatchClock_update` 0x46FF60, per frame:

```c
DAT_0065f1d0 += DAT_0065f1f0;                                   // clock frames
if (DAT_0065f1d0 > 59) { DAT_0065f1d0 -= 60; DAT_0065f1c4++; DAT_0065f1c8++; }   // real seconds
if (status & DEAD_BALL) {                                       // stoppage
  if (DAT_0065f1ec < 600) DAT_0065f1ec += f1f0; else DAT_0065f1e8 += f1f0;       // first 10 s free
  DAT_0065f1cc = min(DAT_0065f1e8 / 60, DAT_0065f1c0 >> 2);     // injury time <= duration/4
} else DAT_0065f1ec = 0;
if (elapsed == duration && injury && !(status & 4)) { status |= 4; show_added_time(); }
if (elapsed >= duration + injury && phase == IN_PLAY && !MatchClock_canEndPeriod() && !(status & 8))
  { status |= 8; ... Match_onEvent(9 /*time up*/); }
```

- Displayed game time (`MatchClock_toGameSeconds` 0x437BF8): `gameSec = (sec·60 + frames)·45 / dur`
  (×15 for extra time), +2700 for the second half; one real second = 45 / halfLenMinutes game seconds.
- `MatchClock_canEndPeriod` 0x46FB70 lets an attack in the final third finish, at most 30 s past
  duration + injury (strong).

## 7. Match state machine

State variables (confirmed by writes/reads):

| Variable | Meaning |
|---|---|
| `DAT_0065f22c` phase (set only by `Match_setPhase` 0x455418) | 0 none; 1/2/3/4/5 throw-in / corner / goal kick / penalty / free kick being taken; 6 penalty shoot-out; 8 whistle pause; 9 ball in play; 0xA foul + booking; 0xB set piece lining up (kicks blocked); 0xC kick-off; 0xD goal celebration; 0xE half time; 0xF end of normal time (unverified); 0x10/0x11 full time / match decided; 0x13 shoot-out miss; 0x14 near-miss reaction; 0x15 intro of the `DAT_0065ef00` mode (unverified) |
| `DAT_0065f230` restart type | 0 kick-off, 1 throw-in, 2 corner, 3 goal kick, **4 penalty, 5 free kick** (event 7 sets 4 when `Rules_registerFoul` 0x471BD4 found the foul inside the defending penalty box), 6 shoot-out kick, 8 period end |
| `DAT_0065f228` status bits | 1 dead ball (stoppage time runs), 2 kick-off pending, 4 added time shown, 8 period over, 0x10 match over |

`Match_selectEventDispatcher` 0x46F630 installs one of four event dispatchers in pointer 0x58104C:
`Match_onEvent` 0x470F98 for normal play, 0x4715F8 for a penalty shoot-out period, 0x473B20 for training,
0x4741A0 when `DAT_0065ef00` is set (unknown presentation mode). `Match_onEvent` (EAX = event, EDX = team):

| Event | Action |
|---|---|
| 0 | kick-off: status \|= 2, restart = 0, phase 0xC, push sequences 3, 4 |
| 1 | throw-in (from `Rules_checkBallOut` 0x4705B4, touchline) |
| 2 | corner (goal line, last touch by defending side; per-team corner counter) |
| 3 / 0x10 | goal kick |
| 6 | goal: score with game time, sudden-death / golden-goal end checks, reposition, push sequence 7 then 4 |
| 7 | foul (`Rules_resolveFoul` 0x4719BC, yellow/red card logic) → restart 4 (penalty) or 5 (free kick), sequence 5 |
| 8 | offside, raised only by `Rules_checkOffside` 0x4BC610 when the offside option `DAT_0065ef54 & 2` is on → free kick, sequence 6 |
| 9 | time up: restart = 8, push sequence 9 |
| 0xB | resume play: clear status bits 0–1, phase 9 |

Restart choreography uses a 5-entry queue (`MatchSeq_push` 0x471F78, `MatchSeq_startNext` 0x472344) and
the handler table **0x581008**; `Match_updateRules` calls the current handler every frame with the frames
spent in the sequence (`DAT_006675f0`). Each handler is a small frame-counting state machine (timings in
60 Hz frames):

| id | Handler | Behaviour | Confidence |
|---|---|---|---|
| 1 | `MatchSeq_halfTimeWhistle` 0x4722E4 | phase 8, whistle, wait 60 | strong |
| 2 | `MatchSeq_fullTimeWhistle` 0x472244 | phase 8, three whistle blasts 45 frames apart | strong |
| 3 | `MatchSeq_preKickoff` 0x4720A4 | waits for the kick-off cut-scene, skip flag or 0x5DC0 frames | strong |
| 4 | `MatchSeq_takeRestart` 0x472ED8 | lines players up for the restart type (0x46F3EC), places the ball, `Match_setPhase(restartType)`; play resumes on event 0xB | confirmed |
| 5 | `MatchSeq_foulAndBooking` 0x4732A8 | phase 0xA, whistle after 15, card at 60 (second yellow → red), referee cut-scene, sending off, abandoned match if too few players | confirmed |
| 6 | `MatchSeq_offsideFreeKick` 0x4736F8 | phase 0xB, positions the wall/players (−0x60), wait 120 → sequence 4 | strong |
| 7 | `MatchSeq_goalCelebration` 0x472C38 | phase 0xD, celebration cut-scene, replay, ball to centre | confirmed |
| 8 | `MatchSeq_shootoutMiss` 0x4727B4 | phase 0x13, cut-scene, replay, next penalty | strong |
| 9 | `MatchSeq_periodEnd` 0x4723F8 | `Match_setPhase(nextPhase)` 0xE/0xF/0x10/0x11, period-end cut-scene | confirmed |
| 10, 11 | `MatchSeq_trainingResetBall` 0x473D5C, `MatchSeq_trainingDrillEnd` 0x473F84 | training mode | strong |
| 12 | `MatchSeq_shootoutKickTimeout` 0x4737FC | after 360 frames without a goal, the shoot-out kick counts as missed | confirmed |
| 13, 14 | `MatchSeq_handler13` 0x473834, `MatchSeq_handler14` 0x473938 | phase 0xB set-piece setups; triggering events 0xD/0xF not found | unverified |
| 15 | `MatchSeq_nearMissReaction` 0x472A08 | phase 0x14, reaction animations before the goal kick (event 0x10) | strong |
| 16 | `MatchSeq_handler16` 0x474094 | ends the match in the `DAT_0065ef00` mode | unverified |

`Rules_checkBallOut` 0x4705B4 (cleaned):

```c
if (|ball.x| >= W/2 + r) { if (phase == 9) Match_onEvent(1, team); return; }   // throw-in
if (ballFlags & 2)       { /* resolve scorer / own goal */ Match_onEvent(6, team); return; }
if (phase != 9) return;
ev = ((ball.z >= 0) == lastToucher->team->side) ? 2 /*corner*/ : 3 /*goal kick*/;
Match_onEvent(ev, team);
```

## 8. Kicks (confirmed unless noted)

```
user action handler (table 0x58CCF8) / AI code
  -> Kick_planToPoint 0x4D0BF0 (mode 6) or Kick_plan 0x4D0CFC : request at player+0x190 (0x58 bytes)
  -> Kick_arm 0x4D0BB4 (pending), animation plays
  -> Kick_execute 0x4D07B0 at the contact frame: switch(mode) -> velocity solver -> Ball_kick(T, v, spin, frames)
```

`Ball_kick` 0x475430 takes the velocity in registers plus two stack arguments, spin and the number of
frames to precompute (−1 → 60, else ≤ 180).

| Mode | Wrapper | Velocity |
|---|---|---|
| 0 | `Ball_kickLob` 0x4B9BC0 | ≤ 480 units: ground pass; else first row of the lob table 0x588F38 (12 rows, vy = 1.5 … 4.5) whose range covers the distance |
| 1 | `Ball_kickWithVelocity` 0x4B9DFC | raw velocity |
| 2 | `Ball_kickGroundPass` 0x4B95E8 | vy = 0, speed = `Flight_groundSpeedForDistance(dist)` 0x5060E8 |
| 3 | `Ball_kickTimed` 0x4B96C0 | horizontal = dist·tbl[T] (cap 35.0), vy = `Flight_vyForTime(T)` (cap 25.0) |
| 4 | `Ball_kickLofted` 0x4B9784 | flight-to-target solver, caps 30.0 horizontal / 25.0 vertical |
| 5 | `Ball_kickDriven` 0x4B9918 | given horizontal speed (≤ 30.0 or volley limit), low-arc vy |
| 6 | `Ball_kickToTarget` 0x4B9A1C | to a target point at the kicker's maximum kick speed `0x590680[attr+0x38]`: 20…30 u/frame by rating (rating 3 → 23, 19 → 30) |

- First-time shots/volleys (`Kick_volleyLimits` 0x4B9854): horizontal `attr[+0x34]/4 + 5.5 + 0.65·incoming`
  (cap 23.5), vertical `3.0 + 0.4·incoming` (cap 10.0).
- Automatic curl for passes and crosses: `spin = ((rand & 15) + 3)·500`, limited near the lines.
- Table 0x672A24 (`Ball_buildFlightTimeTable` 0x4BA91C) is built by simulating the exact drag and curve, so
  `dist·tbl[T]` reaches a target in T frames; the closed-form helpers 0x505CD0–0x506400 use constants
  0x59024C… (`1024·ln(1 − 0xEB/65536)` = −3.678467, terminal vy `−g/(1−a)` = −51.591476; others unverified).
  The port should copy these tables byte for byte.
- Kick kinds (request +0x50, strong): 1 pass, 2 chip, 3 cross, 4 shot, 9/10 header/chest, 0xE back-heel;
  0xB/0xC goalkeeper distribution (unverified).
- Button-hold power factor `1.3 − clamp(hold/40, 0.3, 1.0)` (`Player_setKickPowerFromHold` 0x4E26D4); which
  solver argument consumes it is open.

## 9. Players (summary; details in the GameplayAI notes)

- 22 player objects of 0x26C bytes at **0x65AA60** (team 1 at 0x65C504); team blocks at 0x65A2D0 + t·0x3C8
  (side at +4, player pointers at +0x184, mentality 0..4 at +0x208, possession flag bit 1 of +0x3C4) (confirmed).
- Movement sub-object at player+0xB8: position 16.16 at +0xBC.., integer position at +0xD4/+0xD8/+0xDC,
  facing at +0x130 (1024/turn), speed at +0x14C (confirmed). Movement is root-motion driven by the animation
  clips (MOAI.VIV); speeds are capped by 0x58AD60 = {12.0, 5.0, 5.0} u/frame by turn class (strong).
- `Player_initMoveParams` 0x4BBBF8 (confirmed), A = match attribute record (player+0x28, ratings 3..19):

```c
run    = (A[0x40] & 1) ? 3.0 : tbl_590590[A[0x3a]];          // 4.3 .. 6.0 u/frame (keeper in own box: tbl_5908b0, 4.8 .. 5.5)
sprint = run + tbl_5905e0[A[0x2f]];                          // bonus 1.72 .. 2.96
accel  = decel = tbl_590540[A[0x2f]];                        // 0.175 .. 0.475 u/frame^2 (reciprocals cached)
sprintAccel = bonus / 2;
turnAgility = min(A[0x2a] >> 2, 12);
p[0x168] = (26 - A[0x32]) / 32;
```

  So A[0x3A] = speed, A[0x2F] = acceleration, A[0x2A] = agility, A[0x33] = stamina (fatigue rate table
  0x590810, flat 2.0). Fatigue (`PlayerAttr_fatigueTick` 0x479028, from `Team_applyFatigue` 0x451BB4 every
  5 game minutes) lowers ratings and re-runs the setup; injuries cap speed at 3.0 (confirmed).
- Controls: tap/hold/double-tap gestures (hold > 11 frames) per button feed 14 situation tables at
  0x58C648 → action handlers 0x58CCF8. With the ball: pass = kick code 5, lob = 4 (0x13 chip in the shooting
  zone), shoot = 0x12 in the attacking third else 6, through = 8 (strong). Default keys A lob, S pass,
  D shoot, W sprint, Q evade/foul, E through, Ctrl/LShift and Alt/Ins skill moves, Space in-game management,
  arrows move (confirmed, tables 0x57E130/0x57E188, matches the manual).
- Positioning: formation tables from GEN4TBLS.T (`Formation_loadTables` 0x4CE374): 17 slots × 299 ball
  zones (13 × 23 grid, `Formation_ballZone` 0x4CF230) × {attack x,z; defence x,z} int8 scaled ≈ 32 units,
  lerped by mentality (`AT`, `DF` tables) (confirmed). Player ratings come from FCDB records copied into
  0x44-byte match records at 0x65E230 + t·0x60C and clamped to 3..19 (`Team_buildMatchPlayerAttrs` 0x478B08,
  `PlayerAttr_clamp` 0x478520) (confirmed).

## 10. Open questions (priority order for the port)

1. Meaning of the kick "lift" parameter for modes 4/6 (apex height?) — full decode of the root finders
   0x5062A8/0x506394; which solver argument consumes the button-hold power factor (player+0x1EC).
2. Team AI decision routines 0x4D2644, 0x4D39E4, 0x4D2F24, 0x4D35AC, 0x4D2A44, 0x4D3DBC (passing choice,
   marking, pressing) and which situation selects each control context (callers of 0x4E1598).
3. Triggers of events 0xD/0xF (sequences 13/14) and the `DAT_0065ef00` mode; set-piece kick codes 0x53–0x5A.
4. Meaning of the surface-table indices and of fun-mode bits in `DAT_0065ef55` (1 side walls, 4 big curve,
   0x10 possession timer); rating A[0x32].
5. AISEQS.TBI / AITMPS.TBI animation sequence tables (passed to `Match_setupOptions` 0x4544D0).

## 11. Additional findings from the native port (2026-10)

- **RNG** `Rng_next` 0x4BB000: a lagged add-with-carry generator over six 16-bit words at 0x589038..0x58904C, plus a ripple counter. It returns 0..0xFFFF and stores the result in 0x65F2E0. `Rng_seed` 0x4BAFD8 sets word i = (signed char)"ArCaDe"[i] + seed<<25 and is called from Match_init 0x4546F8.
- **Time-slice split list** 0x677474 (20 × {delta, prev, next}). `Sim_scheduleSplit` 0x4DFFB8 is called by player states (0x4BFC4C, 0x534D34, …). It forces a Sim_frame boundary N frames ahead, and the remaining slice time carries into the next tick (0x677570).
- **Fast-forward**: the restart sequences set DAT_0065f278 bits 0x40/0x80 through 0x454E3C. While they are set, Sim_advance runs 30-frame slices (clock dt 2 frames under 0x40, 30 under 0x80 alone) until the phase is 9, then runs one more slice. Sim_advance also clears the low byte of the scaled dt (`mov [esp], bl`).
- **DAT_0065F2B4** is the shared focus vector: the head aim of every player in 0x4BC124, and the camera. Sim_frame points it at a possessor whose ball height is ≤ 0x30, otherwise at the ball.
- **Restart sequences**: 0x4CB7FC/0x4CB904 move the movement object 0x66764C. This is most likely the referee (states 0x83–0x85 face 0x667668), not the camera. The cut-scene path is `CutScene_playForEvent` 0x4643F0, which always sets 0x66341C = 1 and starts a script only when one matches.
- **Card bits** 0x4D0338 in attribute byte +0x40: a yellow sets 2 and clears 4; a second yellow becomes `(f & 0xD5) | 0x28` (red + sent off); a red sets 0x28.
- **Kick_plan** 0x4D0CFC takes (EAX player, EDX vec, EBX mode, ECX coord mode, stack target*, lift, useHigh, spin, kind, animClass, a6, int8 animArg). It uses 17 animation classes (jump table 0x4D0CBC) and the animation tables 0x58B158/0x58B180/0x58B1A8, indexed moving*10 + side*2 + left. Side classes are 0x55/0xC7/0x180.
- **Animation engine**: `docs/SIMULATION_STATUS.md` lists the ported functions. Engine time is 8.8 frames. A clip key spans 0x200 << (flags & 1). Key indices are clamped to [0, keys − 1] (0x5034F0). The yaw interpolation uses `(ya − yb) & 0x3FF` with (1 − frac) on the long side (sic). A synced locomotion clip starts at the best gait-phase key among its first 6 keys (0x50093C).
