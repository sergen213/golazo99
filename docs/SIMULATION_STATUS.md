# Match simulation — reconstruction status

Module `simulation/` (lib `f99_sim`, namespace `f99::sim`): a disassembly port of the FIFA99.EXE v1.1
match simulation. Every function names its exe address in the source. Exe numeric tables are copied
byte-exact with `tools/sim-tables/dump.py` and keep their `// exe 0xADDR` comment. Large data is
loaded from the user's game files: FCDB.DBI, GEN4TBLS.T, AISEQS.TBI and MOAI.VIV.

Status: **f99_sim links** (F99_SIM_LINKS defaults to ON). f99-simrun plays complete deterministic matches
(goals, restarts, fouls, cards, substitutions, both periods, extra time and shoot-outs). Under the differential
oracle, the mapped fields after Sim_advance and period changes were **byte-identical to the exe** from kick-off to
full time in five recorded matches (extra time and shoot-outs included); see "Differential oracle" and
"Measured match results" below.

Legend: **exact** = transcribed instruction by instruction; **partial** = exact except what is
listed; **untraced** = isolated behind a named `untraced_*` function (or absent).

## Core (simulation/include/f99/sim: fixed.hpp, rng.hpp, pitch.hpp, world.hpp, sim.hpp; src/sim.cpp, world.cpp)

| exe | ours | status |
|---|---|---|
| fx rounding (`imul; shr; shl; adc`), truncating, idiv | `fx`, `fxt`, `fdiv` | exact |
| 0x46DDB0 sin/cos (table 0x582EB4) | `sinCos` | exact |
| 0x4BB8F8 atan2 (table 0x59F104) | `atan2i` | exact |
| 0x4BAD9C / 0x4BADD4 octagonal distance | `octLength`, `octDistance` | exact |
| 0x4BB0D0 / 0x4BB11C offset by angle | `offsetInDirection` | exact |
| 0x4BB000 RNG, 0x4BAFD8 seed ("ArCaDe" + seed<<25) | `Rng::next/seed` | exact (the exe's match seed comes from the input module's generator 0x466FD0; restarts re-seed with seed+12) |
| 0x455930 pitch sizes + derived globals | `Pitch::make` | exact |
| 0x4550C0 Sim_frame | `Sim_frame` | exact; the commentary service 0x46A7DC runs as `Commentary_frame` (section below); the cut-scene engine (Script_tick 0x463DD4, Script_runActors 0x462824 when 0x6633D8 & 8) runs (aiscript.cpp, docs/formats/AISCRIPT.md) |
| 0x4DFED4 time-slice dispatch + 0x4DFE80/0x4DFFB8 split list | `Sim_dispatchTimeSlice`, `Sim_initSplitList`, `Sim_scheduleSplit` | exact |
| 0x454ED8 Sim_advance (game speed, low-byte clear, fast-forward bits 0x40/0x80) | `Sim_advance` | exact except presentation triggers |
| 0x454E94 frame stamp, 0x4D02AC possession by third, 0x4560D8 territory | sim.cpp | exact |
| Match_run 0x40A664 / MatchLoop_runPeriod 0x41B480 | `SimRunner` | partial: the caller feeds 30 Hz ticks (dt 0x20000); render interpolation is `renderInterpolation(ms)` |

## Commentary detectors (src/commentary.cpp, include/f99/sim/commentary.hpp)

The exe runs its commentary detectors inside the simulation and they feed back into it: the kick reach draw
(0x49715C) decides ring writes, and the ring decides whether 0x4D66BC calls Player_cachedDistance (cache 0x676604).
So `World` owns the action ring, the detector globals, the statistics table 0x667044, the delayed-callback
queue 0x6673E4 and the rand stream 0x49715C (`rand2`). Speech, crowd and audio are reached synchronously in exe
order through `CommentarySink` (null = silent, oracle-equivalent to stubbing the exe's audio entry points).
`SimRunner` takes the sink and the rand2 state before Match_init.

Ported (exact, oracle-checked; `F99_ORACLE_*` match runs compare `commentary.*` and `rand2.s`):
- Ring 0x505084 / 0x505188 / 0x50510C / clear 0x504FBC, with every sim-side writer: 0x475333, 0x4752AC, 0x5371EF,
  0x538691, 0x53992F, 0x53F29B, 0x4D4400 (0x53694A), 0x4D458C, 0x4D539C, 0x4D45A0 (0x473730), clears 0x535E29 / 0x47361F.
- Kick tree 0x4D54F8: shot 0x4D55A0, pass 0x4D5754, lane 0x4D5DF0, deferred check 0x50503C / 0x504FF0 and the
  callbacks 0x4D5870 / 0x4D58EC / 0x4D59A8 / 0x4D5A64 / 0x4D5B8C (with 0x4D5D80, 0x4D5ED8).
- Touch detectors 0x4D6054, 0x4D61BC → 0x4D6364 / 0x4D66BC (0x4D68BC) / 0x4D9790, goal area 0x46AE30.
- Per-frame service 0x46A7DC: period class 0x46A850, ball zone 0x46A8D0 / 0x46A914, tracker 0x46A9C4 → run
  detector 0x4D9968 / 0x4D9C48, queue runner (0x46AC08 / 0x46AC74 / 0x46ACFC) with 0x4D5FB0 and 0x46C544.
- Inits 0x46A4F4 / 0x46A534 / 0x46A6B4, 0x46A704 / 0x46A728, 0x46A760 / 0x46A790 / 0x504F54; period end 0x46A7D4 /
  0x46C5B8 with the match-over bonus 0x46C60C; stats 0x46AB24; bounce thud reset of 0x667018 (0x4A2ED4).
- Event detectors, all with their sim call sites: tackle/foul chain 0x4D6A40 / 0x4D6AAC / 0x4D6AD0 / 0x4D6ADC /
  0x4D6AF0 / 0x4D6B00 / 0x4D6BA0 (queued report 0x4D70C4) / 0x4D9D20 (script sound 30, seq5/6 via 0x4D9D14),
  set pieces 0x4D444C / 0x4D5250 / 0x4D53B0 / 0x4D90D8, shot ended 0x4D4624, woodwork 0x4D930C / 0x4D9564,
  keeper parry 0x4D9150, keeper touch 0x4D7218 (0x4D7B84, 0x4D7BF4, 0x4D7D94, 0x4D9870; all six keeper-state
  sites), goal 0x4D7FE8 (0x4D8BC8, 0x4D8C18, 0x4D8ED8; 0x47122A and the shoot-out 0x4718E9 outside training),
  substitution 0x480570 with its queued line 0x4805B0, 0x4D71E0 (f27c = 1, inlined), 0x4D9F70 (cache memset).
- Audio-side calls from sim code go through `CommentarySink::call`: 0x4806EC, 0x48082C, 0x4803E0, 0x48067C,
  0x480958, 0x504348, period-end table 0x46B010, 0x46C4E4, 0x4A2DB0, 0x4A2E20, 0x4A2EA8, 0x4D6AE4, 0x4A2F20,
  ball sounds 0x4A2818, crowd 0x4A2D68 / 0x4A2CD4 / 0x4A2470, script sounds 0x463004. Two return a value the sim
  branches on: 0x4D7E30 (saves-count line said -> saveLine 0x58B66C) and 0x4D9000 (goal-tally line said); the
  null sink returns 1, as the oracle's exe-side stubs do. 0x4805B0 reads the sink's lastGroup (0x667354).

Match load: 0x46A4F4 runs twice. Match_loadAIData 0x40A354 calls 0x4546F8 (0x40A3B1), then the audio init
0x40A5D4 -> 0x40A5B8, which allocates the queue pool (0x46A2B0) and runs 0x46A4F4 (0x40A5CD); scripts load
(0x40A240) at its end. Match_run 0x40A79E -> 0x40A414 then builds the period table (0x454888) and runs 0x46A4F4
again (0x40A4A1). Both are skipped when replay state 0x436500() == 3. SimRunner and the oracle run it twice; the
second run resets everything but the first one's two rand2 draws.

Untraced / not modelled: EBX volume at the woodwork 0x4A2818 sites is a stale register. Queue nodes are heap
pointers in the exe and are not oracle-mapped. The Director (sink) writes f308 / f314 / f368 inside call(); the
oracle stubs those functions on both sides.

## Ball and kicks (src/ball.cpp, flight.cpp, ball_tables.inc)

Ported by SimBall. All entries are exact unless noted:
- Ball_init / setSurface / resetForPeriod / placeAt.
- Ball_kick 0x475430, Ball_integrateTrajectory 0x4761A4, Ball_collideStep 0x48407C.
- Collision: posts, crossbar, nets and fun-mode walls 0x4820F8..0x483EF0; goal-line crossing and Ball_markGoal.
- Ball_consumeTrajectory 0x47576C, Ball_update 0x476A80 (including dribble).
- Possession: 0x475194 / 0x47533C / 0x4753DC.
- Forecast readers 0x476BD0..0x47701C.
- All seven kick modes 0x4B95E8..0x4B9DFC with their solvers 0x4BA21C..0x4BAB90.
- Closed-form flight helpers 0x505CD0..0x506400 (integer, no x87).
- Flight-time, spin and lob tables, built at init with the ported code.

Untraced or presentation:
- Sounds (0x4A2818 ball sounds are presentation; the bounce thud 0x4A2ED4 goes through the commentary sink).
- Trigger `[0x581BB0](0x11)` after a cross hits the woodwork.
- Whether the stand walls are enabled: the stadium setup 0x41CEDF is untraced, and `stadiumWalls = 1`.
- An uninitialised stack read in 0x4BA524 when the root finder fails; it is set to 0.

## Kick request pipeline (src/kick.cpp)

Ported by Simulation, exact:
- Kick_clearPending 0x4D0770, Kick_execute 0x4D07B0 (auto curl, mode dispatch, control transfer), Kick_arm 0x4D0BB4.
- Kick_planToPoint 0x4D0BF0, Kick_setRequestParams 0x4D0C68, Kick_plan 0x4D0CFC (all 17 animation classes; tables 0x58B158/0x58B180/0x58B1A8/0x58B1D0), Kick_setAnimParams 0x4D1708.
- Player_executeKick 0x4E3478 (kick code table, aim helpers 0x4E3D88..0x4E4D8C incl. the receiver finder),
  Player_executeKickDeferred 0x4E3380, Player_onAnimContact 0x4BDF38 (kick.cpp); Player_requestKick 0x4E28CC (input.cpp).

## Rules, clock, state machine (src/rules.cpp)

Ported by SimRules; the sequences are by Simulation. Exact:
- Lifecycle: Match_setupOptions 0x4544D0, Match_init 0x4546F8, Match_buildPeriodTable 0x454888, Match_startPeriod 0x454B14, Match_resetPhase 0x454CFC, Match_setPhase 0x455418.
- Event dispatch: Match_selectEventDispatcher 0x46F630, Match_onEvent 0x470F98 (all events), the shoot-out dispatcher 0x4715F8 with record/winner, the presentation dispatcher 0x4741A0.
- Clock: Match_updateRules 0x46F878, MatchClock_update 0x46FF60 / updateAlt 0x473A00 / canEndPeriod 0x46FB70 / toGameSeconds 0x437BF8.
- Period end: decidePeriodOutcome 0x46FDE4, requestPeriodEnd 0x471F30, sudden death 0x470EFC, abandon 0x470E70 / 0x4D03D0.
- Fouls and offside: Rules_checkBallOut 0x4705B4, Rules_registerFoul 0x471BD4, Rules_resolveFoul 0x4719BC, Rules_checkOffside 0x4BC610 / 0x4BC8F0.
- Restart spot 0x46F3EC, handicap 0x45564C, statistics and card log.

Restart sequences (queue 0x6675BC, handler table 0x581008):
- MatchSeq_push 0x471F78, clear 0x471FA8, startNext 0x472344, reset (sequence part of 0x46F2EC): exact.
- All 16 handlers are ported with frame-exact waits: 1 0x4722E4, 2 0x472244, 3 0x4720A4, 4 0x472ED8, 5 0x4732A8 (card bits 0x4D0338), 6 0x4736F8, 7 0x472C38, 8 0x4727B4, 9 0x4723F8, 10 0x473D5C, 11 0x473F84, 12 0x4737FC, 13 0x473834, 14 0x473938, 15 0x472A08, 16 0x474094.
- Cut-scene scripts run through the ported AISCRIPT engine (`simulation/src/aiscript.cpp`): `CutScene_playForEvent` 0x4643F0 selects and starts a script, `CutScene_isReady` 0x46520C / `CutScene_playerReady` 0x465294 wait for it, and `SeqTrigger_busy` 0x474A44 is exact (handlers 0x4678DC / 0x4680F4 / 0x46810C).
- Whistles, replay and the camera are presentation. The referee movement (0x4CB7FC / 0x4CB904 on object 0x66764C)
  is ported (motion.cpp; see "Referee, squad, motion"), and sequences 13/14 wait for the referee's M+0x54
  (0x6676A0) <= 0x20. Commentary runs in the sim (see "Commentary detectors").

Untraced:
- (The substitution queue is ported: squad.cpp, sheet +0x22/+0x24/+0x26. It is filled by the AI 0x453E58, by injuries
  (State085) and by the in-game menu through Squad_substitute_49F03C + Squad_applyLineup_49F140. It is drained
  at restarts by seq 4's 0x471FD4, which fires trigger 0xC once per run of substitutions (0x581050), and
  carried out by states 0x186/0x187 with triggers 0xD/0xE/0xF.)
- (`CutScene_pickEndScript` 0x46549C is ported in aiscript.cpp.)
- (0x46CDE0, called at match end outside friendlies (0x4724CE), is the bare `ret` closing 0x46CC44's epilogue:
  nothing to port. Competition results come from the front end's own full-time code, not from the sim.)
- (The training module 0x46D420..0x46DD5C is ported in training.cpp: drill set-up 0x46D420 (block zeroing, team
  set-up 0x46DCEC with descriptors 0x580E60/0x580EAD and 0x4A0074, pad rebinding, human side 0x66742C), restart
  0x46D570, history 0x46D658, spots 0x46D704/0x46D7BC/0x46D83C, scoring 0x46D9A8/0x46DA18, deferred warp
  0x46DB28 and line-up 0x46DC0C. Seq 10 now runs the aiming pad path 0x473F3F, and seq 11 fires triggers 2/9.
  `SimRunner::startTrainingDrill` (f99-simrun `--drill T,N0,N1,K0,K1`) is the PMOBJEC/PMPAUST entry point.
  0x46D2C8/0x46D314 (result helpers for the competition/commentary code) are not called by the sim.)
- (The set-piece aim helpers 0x44C3E0/0x44C560/0x44C5B4 are ported in input.cpp; item 33 lists their triggers.)
- (Referee position 0x667668 is `Referee_posI` = the referee movement object's posI, rules.cpp.)

## Teams, formations, team AI (src/formation.cpp, team.cpp, ai.cpp, team_phase.cpp; formats/gen4tbls)

Ported by SimTeamAI; see its function table in the git history and the header comments. Exact:
- The GEN4TBLS.T parser and `docs/formats/GEN4TBLS.md`.
- Ball zone 0x4CF230, slot binding and caches, formation targets 0x4CF450/0x4CF5F8/0x4CF678, all 22 positioning callbacks 0x58B0B0.
- Team_updateTactics 0x4536A8 and its pickers, Team_updateSupportTargets 0x453B5C, Team_autoMentality 0x451860, Team_lateGameTactics 0x455730.
- Marking and pressing: 0x4D2644, 0x4D2F24, 0x4D35AC, 0x4D2A44, 0x4D39E4, 0x4D3DBC, the offside trap and press 0x4DA3C4/0x4DA670, the phase set-ups 0x452D10…

Untraced:
- (PlayerAttr 0x478CBC is ported as PlayerAttr_raiseSpecial_478CBC, player.cpp.)
- The front-end squad reduction and tag matching 0x524890/0x524DD4/0x5246EC/0x522EA4.
- The 0x49EBCC tail calls.

## Animation engine (src/anim.cpp, anim_tables.inc)

Ported by Simulation from the disassembly, exact:
- Engine: pool 0x45F648/0x45FA10..0x45FB08, rate/angle/root setters, keys 0x45FC30, yaw 0x45FC9C, root 0x45FD24, bone 0x45FEBC, advance 0x460050, list advance 0x46041C, setup 0x460440, marks 0x460594, play 0x460604/0x460674, accessors 0x460778..0x460818.
- Callbacks 0x4CC2A4/0x4CC408/0x4CC520/0x4CC608.
- Player layer: Anim_play 0x4CC9BC, start 0x4CCCFC, selectLocomotion 0x4CC028 (tables 0x59F81C..0x59FC2F), trySkill 0x4CCD14, init 0x4CC918, moveStep 0x4CCD80, updateScripted 0x4CCFC0, setDrift 0x4CD2F0, contactInfo 0x4CD3B0, predictEndPos 0x4CD60C, boneHeight 0x4CD70C, clip frames and marks 0x4CD7D8..0x4CD95C, yawAt 0x4CD998, playScripted 0x4CDB70.
- Synced-locomotion phase match 0x545530/0x50093C, mirror foot flags 0x500650.
- Load passes 0x4CBD9C/0x4CBDD4/0x4CBEA0 (they run once on MatchData in `loadMatchAnimData`).

Skeleton (src/skeleton.cpp + glue in anim.cpp), exact:
- Key decode 0x5034F0 for channels 9.. (raw blocks 0x5006B0/0x5006FC, delta codecs 0x54CDE4 and 0x54CEB4 with
  tables 0x54CC40/0x54CDA4), done for every key at load (the per-instance 4-key window gives the same keys).
- Pose sampling 0x500BB0 / 0x501B58 (store) and 0x501178 / 0x502338 (cross-fade blend, hemisphere 0x5010C4):
  clip masks +0x1C/+0x20, mirror slot table 0x58E4D8, slot-0 turn by -angle (half angle for the quaternion).
  The single-key functions are the 16-step lerp at t = 0, so one routine covers all four.
- Normalise 0x5019F4 (isqrt 0x485800), head yaw 0x502EDC, head pitch 0x503084, FK 0x503430 / 0x5032AC /
  0x46DF80 / 0x54CBC4 (parents 0x58E518, truncating `shrd` translation).
- Instance glue: Anim_evalSkeleton 0x460ACC, 0x4609B4 / 0x460854 / 0x4608F0 (blend flag [0x580A18]+0x28 is
  always 1: set by 0x45F648, setter 0x45F704 has no caller); Anim_poseExtent 0x4CDD54 with 0x4CDA80 / 0x500AC8 /
  0x500710 / 0x4BAE64, feeding the PlayerAI_reset keeper-table bytes and 0x535384.
- Pose scratch 0x6757FC = `AnimShared::pose` (hashed), shared by every player like in the exe; 0x4CC6B0 fills it
  from clip AAAAAA key 0 (0x45F960) and only masked slots are ever rewritten (MOAI masks 0x2491 / 0xFDBF).
- tests/test_sim_skeleton.cpp: all 637 MOAI clips decode identically to formats/anim; bones of plain,
  interpolated, turned, mirrored and cross-faded instances match a double-precision model within 0.0022 gu.

Untraced / deviations (skeleton):
- The exe's renderer rescales the shared scratch's static slots 1/11/14 x (0x468220 -> 0x503220, per drawn player
  height) and runs its own pose evaluations through it, so the keeper block test 0x5437D4 sees the last drawn
  player's scale. Headless there is no renderer: the scratch keeps the unscaled AAAAAA values.
- Codec 0x54CEB4 step indices start at 0xF only for clips with flag 0x4000; otherwise the exe keeps stale instance
  memory (0 here). No MOAI key uses this codec.
- 0x4CDD54 exe faults kept out: uninitialised stack bones when the mark-2 time is negative (zero here), bone record
  -1 when no bone is within 0x7530 (outputs 0), an unset displacement vector when no frame differs (start point,
  outputs 0), and an endless loop past the last key in the forward direction (stopped there).
- `Anim_evalSkeleton` with no instance returns without writing (the exe dereferences null).

Untraced:
- Script-registered anims (id >= 0x1C4, cut-scenes) 0x4CC810.

## Players (src/player.cpp, motion.cpp, player_states*.cpp, keeper*.cpp)

Ported by SimPlayers and SimPorter2. SimPorter2 files: player_helpers.cpp, player_states_idle.cpp,
player_states_run.cpp, player_states_mark.cpp, player_states_keeper.cpp. Done:
- Player_initMoveParams 0x4BBBF8 (tables 0x590590/0x5908B0/0x5905E0/0x590540).
- Team_buildMatchPlayerAttrs 0x478B08, fatigue 0x479028 / 0x451BB4, injury 0x4BD998.
- Player_setState, Player_frameMove 0x4BC124, Team_updatePlayers 0x453A58.
- Motion_* 0x4CB1E8/0x4CB510/0x4CBA60/0x4CB778.
- States 0x000/0x001 and 0x300–0x30E.
- Keeper save data and helpers.
- States 0x002–0x004, 0x080–0x086, 0x100, 0x180–0x18D, 0x200, 0x202, 0x205–0x20C, 0x280/0x281,
  0x380–0x383; choosers 0x535894 / 0x537F98 / 0x53C62C (`Player_animChooser`); Mark_* 0x53C7E0..0x53CE90;
  tackle tables 0x4D18E0..0x4D23F0; keeper guard 0x539F78 / 0x539FCC / 0x53A168 / 0x53A1F8; keeper AI
  0x4BF7D4, 0x4C2658, 0x4C2D80, 0x4C2DD8; helpers 0x4BB1A8..0x4BEBA8, 0x451F4C..0x45299C, 0x4E01EC, 0x4E0448.
- Ported by SimKeeperAI (exact):
  - Keeper states 0x201 0x539280 (hold, walk to the box edge, distribute: human by set-piece kind, AI by
    0x4DC614; statics 0x59F464/0x59F46C/0x59F478 in `PlayerShared`), 0x203 0x539B30 (penalty keeper, dive
    code 0x4C2584), 0x204 0x53A264 (low save, row 0x589C18); box clamp 0x4BF2CC.
  - Keeper planners (src/keeper_ai.cpp): cross 0x4BF830, catch 0x4BFD60, rush-out 0x4C03F4, dive 0x4C0688 /
    0x4C16D0, dive pick 0x4C0C2C, high shot 0x4C182C, low shot 0x4C2688, edge crossing 0x4C2970, save plane
    0x4C1490 / 0x4C232C, intercept solver 0x4BE33C (+0x4C02AC/0x4C0320/0x4C0358/0x4C0390, candidate records
    0x58911C/0x58919C), helpers 0x4BFC7C, 0x4BFCF0, 0x4C0834, 0x4C093C, 0x4C09A4, 0x4C0BCC, 0x4C2290,
    0x4C22C8, 0x4C2BA4, 0x4C2BF4, 0x4C2D00, 0x4BAEAC, trajectory scanners 0x5440F0..0x544404 / 0x476084.
    The scanner globals 0x6A39A0..0x6A39F0 only live across back-to-back calls and are locals here.
  - On-ball AI (src/team_ai_ball.cpp): 0x4DC614, 0x4DCAC8, 0x4DCE94, 0x4DD324 (+0x4DD070, 0x4DD2BC),
    0x4DF2CC; pass/shot evaluator 0x5455C0..0x546B2C (constants 0x59FC30..0x59FDBF, rating tables
    0x590400..0x5904F0); dribble 0x4DC0D8, skill pick 0x4E0A20 (table 0x58B804), 0x4DB7CC, 0x4DB924, kick
    spec 0x4D175C (lists 0x58B1D8), 0x4D1730, 0x4D1838; 0x4BE168 split out of 0x4BE0FC.
  - Team_startPress 0x4DABC8 (ai.cpp; the input action at 0x4E3272 calls it), 0x4DBA34 now writes its EDX
    vector like the exe.
  - Anim choosers: the exe only ever stores 0x535894 / 0x537F98 / 0x53C62C (all Anim_play/Anim_start EBX
    values and chooser out-writes checked), so `Player_animChooser` has no untraced default any more.
  - Exe faults kept out: where the exe dereferences a null ball winner / chaser / nearest team-mate (0x4BE33C,
    0x4BFC7C, 0x4C182C, 0x4DF2CC), the port skips that test (marked `ponytail:` in the source).
- Commentary detectors: src/commentary.cpp (Core section); every detector is ported (see "Commentary detectors").

## Referee, squad, motion (SimPorter3)

Exact (transcribed from the disassembly):
- **Referee** = `players[kReferee]` (22): movement object 0x66764C + anim 0x6675F8. Reset 0x46F39C / 0x46F2EC
  (MatchSeq_reset), Match_selectEventDispatcher 0x46F630 targets/warp, per-frame move in Match_updateRules
  0x46F8AB (Player_frameMove with the EAX = 0 path, or a warp when option bit 0x10 is clear; the match loader
  0x41085F sets that bit, so a normal match needs `opt.rules |= 0x10`), Referee_onPhase 0x470C80 (+0x470BB8),
  and the referee calls in sequences 3/4/5/6/7/8/9/13/14/15/16 (13/14 wait for referee M+0x54 <= 0x20).
  `Referee_posI` 0x667668. These calls used to be labelled "camera" and dropped.
- Player_frameMove fix: the exe writes anim+0x28 / +0x2A (head pitch / yaw targets); the port wrote them one field off.
- **Squad module** (squad.cpp): 0x49ED4C, 0x49ED84, 0x49F454, 0x49F03C, 0x49F140, 0x49F5E8, 0x49F630, 0x49FA48,
  0x49F684, 0x49F804 (Team_sendOff, which reorders team.players[]), 0x49FA00, 0x4A0260, 0x49FB38, 0x49FCBC,
  0x49FDC8, 0x49FF44, 0x4A0134, 0x4CF0AC, 0x4A0888, 0x4A0E24, 0x4A0AA0 (set-piece takers), 0x49EB10, 0x4A08FC,
  0x4D0704, 0x4D06B8. AI substitutions 0x453E58 / 0x453FD8 were labelled commentary in Sim_frame; they consume
  RNG and are now called. The sequence-4 substitution 0x471FD4 is real. Added Options::maxSubs (0x65EEE8).
  Code that assumed pid == team*11 + i (Team_updatePlayers, applyFatigue, bindSquadMember, squadOf) now uses team.players[].
- **Motion:** Motion_setVelocity 0x4BB1A8, Motion_facingBall 0x4CBA30, Motion_turnSettled 0x4CBC6C,
  Motion_rootMotionPre/Step 0x4CAB40/0x4CAED0 (motion.cpp), Motion_updateHeadAim 0x4CD00C (anim.cpp).

Untraced / deviations in this block:
- With no front-end tactics block (`f99-simrun`), slot tags start as squad indices and takers are allocated
  from attributes by `Team_allocateTakers` (0x4A0AA0). A supplied block (`makeMatchSetup`) instead carries
  DB ids. `Team_convertTacticsIds` (0x49E970) converts them when byte +2 is zero.
- 0x4A0AA0's man-marking lookup `Team_playerBySquad(opp, 0xFF)` can never match (squad indices are < 22), so f1e8/f1ec stay -1.
- 0x4CF0AC with slot -1 (tag missing from a record) would read 0x58B024 in the exe; the port skips it.
- SeqTrigger 0x581050 is presentation; 0x480570 and 0x504FBC are commentary (src/commentary.cpp).

## Remaining work (precise list)

Ported by SimLink (exact, addresses in the source): kick codes 0x4E3478 / 0x4E3380 / 0x4E28CC / 0x4BDF38,
aim helpers 0x4E3D88 / 0x4E4D8C (+0x4E446C, 0x4E4598, 0x4E4780), Player_selectReceiver 0x4BD4B8,
Ball_stopDead 0x4BA1EC; the whole input layer in src/input.cpp (0x4664F8 tail, 0x466860, 0x466888, 0x4668AC,
0x466D40, 0x466D84, 0x466DE4..0x466E94, 0x4554C0 controller binding = `Input_assignController`, 0x4E0DAC,
0x4E0E24, 0x4E1598, 0x4E1690, 0x4E19F8, 0x4E3288, 0x4E330C and all 98 handlers of 0x58CCF8); the set-piece module
0x44C00C / 0x44C230 / 0x44C3E0 / 0x44C560 / 0x44C5B4 / 0x44C5D4 / 0x44C6D0 / 0x44C7F4 / 0x44C9D8; init
0x4511D0, 0x4BB9E0, 0x4BEC34 (+ keeper-table resolvers 0x4BECBC/0x4BEFFC/0x4BF0F0/0x4BF1D0, writing the
now-mutable keeper table in keeper_data.cpp), PlayerAttr 0x478D18/0x478E60/0x478EDC/0x478F88 (+0x47881C,
0x4788F4, 0x478980, 0x478C60, 0x478CBC), 0x451CA0/0x451CEC; cut-scene readiness 0x465294 and DAT_00663420
(no-script path). Match_updateRules now clears DAT_0065F2A4 as `w.pl.current` (the duplicate MatchState::f2a4
field was removed). Not modelled in input: analog sticks (controller +0x30 is never set on PC), player shouts.

Still open:
1. (done) Anim_evalSkeleton 0x460ACC and Anim_poseExtent 0x4CDD54, see "Animation engine".
2. (done) f99-simrun JSON log, per-tick hash, `--input` and `Input_assignController`; the tests are in tests/sim.cmake.
   Measured results are under "Measured match results".
3. Scenario to watch, not observed at present: a dispatch 8 from Rules_checkOffside 0x4BC610 on a pass played
   inside a foul sequence. It clears the queue (Match_onEvent always runs MatchSeq_clear 0x471FA8 first), so seq 5
   ends with nothing queued and the fast-forward loop 0x454F49 never sees phase 9. This hung seed 9 at
   45-minute halves while SeqTrigger_busy was a stub returning 0. With the exact busy (AIScript, 0x474A44 +
   ticked handlers), that match and all 30 seeds finish. The path is exe-identical instruction by instruction.
4. (done) Seed 9 / 45-minute halves tick 84107: a foul's free kick re-runs Match_setPhase(5) in the same tick.
   The second Team_lineUp (cb 5, fkPosition) wrote nothing for the wall players, and the port used a fresh zero
   position where the exe keeps the previous player's spot; so the second wall picked another player. Fix 42.

## Differential oracle (reverse/simulation/oracle)

`simoracle.py` runs FIFA99.EXE code under unicorn (static image, never at runtime) next to the port tool
`f99-sim-port` (tools/sim-oracle) and compares state byte for byte after every call. `gen_layout.py`
generates the field map (tools/sim-oracle/layout.inc) from the `// 0xADDR` comments and the record structs
(PlayerState/TeamState/AnimCtl/KickRequest/KickVec at their static_asserted exe offsets). Pointer fields are
normalised to ids. Run with:
`python reverse/simulation/oracle/simoracle.py --port <build>/tools/sim-oracle/f99-sim-port [--only match]`
(venv with unicorn + pefile). The log identifies the SHA-256 of the executable and labels the installed
v1.1 and official patch builds separately (see [executable anatomy](reverse/EXECUTABLE.md)). An unidentified
build does not establish v1.1 fidelity. CTest uses `F99_ORACLE_PYTHON` and skips without the exe, unicorn or
pefile. Rebuild `f99-sim-port` after regenerating the map.

`F99_ORACLE_TICKS/SEED/HOME/AWAY/HALF/TIEBREAK` select the match. `F99_ORACLE_DRILL=T,N0,N1,K0,K1`
runs a training drill instead. `F99_ORACLE_SHOW` sets the number of mismatch rows printed.

- A capped run (default 600 ticks) compares a **prefix**, not necessarily a completed match. `--finish full-time`
  requires a final result. `--finish shootout` also requires both halves, both extra-time periods, a decided
  shoot-out and the winner's one-goal score increment. `test_sim_oracle_shootout` uses teams 0/1, seed 1,
  four-minute halves, tie-break 1 and a 30,000-tick ceiling. `test_sim_oracle_truncated` requires that the
  same comparison fail specifically for incomplete play with a one-tick ceiling.
- The period table (0x65DFB8), event dispatcher (0x58104C), kick order (0x66755C) and shoot-out record
  (0x65EE14) are compared per tick. `Match_recordShootoutKick` (0x470224) writes the taker's name address
  (expanded player +0x28) at 0x65EE3C; the oracle translates native player ids before comparison.
  When the sim halts (match status 0x65F228 bit 0x20), the oracle executes the result branch of
  `MatchLoop_runPeriod` (0x41B4D0 up to, not including, the draw call at 0x41B4FA). Period result
  0x57C604 must agree with `Match_periodResult` before either side advances. Result 1 starts the next
  period on both sides (`Match_startPeriod` 0x454B14, EAX = next index as at 0x40A874). Result 2 calls
  `Match_winnerFromScore` (0x46D2C8; 0 home, 1 away, 2 draw). This reads shoot-out goals (0x65EE64)
  in period type 3, otherwise the match score (0x65E050), not an aggregate across two legs.
- `--only decisions` exercises `Match_decidePeriodOutcome` (0x46FDE4) directly with controlled score,
  tie-break and first-leg inputs. These are branch tests, not recorded matches. Compare the next phase,
  whistle, end team and status against the exe.
- `test_sim_oracle_tactics*` uses `--db-tactics` to hand both sides the same unconverted block with two
  outfield slots swapped, different active formations, designated takers and an unmatched taker.
  The player id at expanded record +0 is read at 0x49E9C9. These are constructed selections from the
  real FCDB squads, not a test of the menu itself. `--difficulty 0..2` is compared with the same single
  human pad script because `Team_setControlLevels` (0x45159C) forces Professional for CPU vs CPU.
  `--surface 0..4` selects a simulation surface, not the rendered weather. `--rules 0x57` enables
  injuries and cinemas and requires the kick-off script request (script state 0x6633D8 = 2).
  Enabling an option alone does not prove that an injury occurred.

Historical comparisons with the earlier field map (not evidence for the additional fields above):
- Leaf tests: RNG, math/trig, Pitch_setDimensions, Ball_init and its tables, Ball_placeAt, Ball_kick, the
  trajectory integration (whole ring), consume and collide, and the intercept solvers.
- `match`: both sides initialise themselves from the same FE data (exe 0x4544D0 / 0x4546F8 / 0x454888 /
  0x454B14; FE block 0x65EF58 built by the port's FE layer). Then Sim_advance 0x454ED8 runs every tick with all
  mapped world globals, 22 players + referee, both teams, controllers 0..3 (minus padBits and the two table pointers)
  and the anim engine (69 instances) compared.
  Human input: `F99_ORACLE_INPUT` takes an f99-simrun `--input` script, or `gen:SEED:TICKS[:c,t,d...]` for
  random pad words from `gen_pads.py`. Binds go through 0x4554C0 before kick-off on both sides; the exe's pad
  reader [0x580D60] = 0x4664F8 returns the scripted word (with its Space remap). Identical to full time: the
  pass/shoot script of test_sim_scripted (15644 ticks); random pads with one controller, with one per team, and
  with two on one team; drills 0..3 with a human on team 0 (including the seq 10 aiming path); 45-minute
  halves with random pads (teams 0/1 seed 12: 94764 ticks; 5/6 seed 70, two humans: 34464 ticks, ended after
  one period). ctest: test_sim_oracle_input1..3 and test_sim_oracle_inputdrill.
  The generated human match cases preserve the old 20,000-tick comparison window. If still
  playing, both engines release all held directions at tick 20,000 and must reach full time by
  tick 24,000. The two-opponent script previously held its last directions beyond the end of
  generated input, repeatedly forcing corners. Drills retain their separate stopping rules.
  Byte-identical from kick-off to full time (every tick, both sides driving the period changes):
  - teams 0/1, seed 1, 4-minute halves: 14782 ticks;
  - teams 0/1, seed 1, 4-minute halves, tieBreak 1: 21770 ticks (two halves, two extra-time halves, shoot-out);
  - teams 110/103 (Man Utd v Aston Villa), seed 0, tieBreak 1: 21998 ticks over 5 periods;
  - teams 110/69, seed 0x1234: 14796 ticks;
  - teams 5/7, seed 3, 6-minute halves: 22001 ticks.
  These cover kick-offs, throw-ins, corners, goal kicks, fouls, free kicks, offsides, cards, substitutions,
  booking/goal cut-scene script runs, keeper play and shoot-outs.
  - teams 0/1, seed 9, 45-minute halves: 162906 ticks (the old tick-84107 divergence was fix 42);
  - sweep (4-, 6- and 8-minute halves, tieBreak 0/1, AI and random human pads with 1..4 controllers and
    device types 0..4): teams 2/9, 40/41, 110/69, 12/77, 60/61, 100/101, 3/4, 88/90, 200/250, 150/151, 7/8,
    275/280, 9/10, 20/21, 22/23, 24/25, 26/27, 28/29, 30/31, 11/12, 13/14, 15/16, 17/18, 19/50, 51/52,
    53/54, 70/71, 120/121, 130/140, 160/170, 180/190, 33/34, 35/36, 37/38, 39/42, 43/44, 45/46, 47/48.
  Training (`F99_ORACLE_DRILL=T,N0,N1,K0,K1`): Match_run's 0x46D420(0, 10, 10, 1, 1), then the drill's
  0x46D420 + 0x46D570, then Sim_advance. Drills 0,4,4,0,1 / 1,4,4,0,1 / 2,5,5,1,1 / 3,0,0,1,1 are identical for
  8000 ticks each, through several drill-end / next-drill cycles. ctest runs 3000 ticks of each
  (test_sim_oracle_drill0..3).

Masked or pinned, each with its reason in the source:
- kick.vec.angle: Kick_planToPoint 0x4D0BF0 hands the caller's EDX record to Kick_plan, which copies 4 dwords.
  The 4th is whatever follows each caller's 3-dword record, and nothing reads it.
- match.skillPlayer: cleared by the possession tracker 0x46A9C4 and read by the touch detector (commentary.cpp).
- State309 0x541468 target local [esp+0x1C]: an uninitialised stack read on the "opponent in 0x304" path.
  The port uses {0,0,0} (`untraced_staleTarget_541468`) and the oracle writes the same value into the exe frame.
- State201 step 6 0x53991C: kick kinds 5..11 pass the never-written record [ebp-0x40] to Kick_planToPoint
  (pointer-sized stack leftovers in the exe). The port zeroes it and the oracle writes zeros into the exe frame.
- Team_lineUp 0x453628 before its first player: a callback that writes nothing (State18C) leaves stack garbage;
  the port uses {0,0,0}. For later players the previous player's spot is kept, exactly.
- Anim clip/key pointers (+0x94/+0xA4/+0xA8 of each instance).
- Keeper goingOut 0x4C0834: a stamp 5 already behind the trajectory ring still passes 0x4760B4, and then
  0x4760E8 returns without writing the forecast point [esp], so the exe reads stack leftovers. The port reads
  {0,0,0} and the oracle zeroes the exe frame at 0x4C08B8 (seen with human pads, 45-minute halves).
- The exe gets the ticked SeqTrigger handlers that the match loader registers (0x474C20: 5/6/8/0x1A/0x14 ->
  0x4678DC camera director, 2 -> 0x4680F4, 0x14 -> 0x46810C replay recorder), so SeqTrigger_busy is
  compared for real. The immediate dispatch 0x474A00 and the recorder callees 0x44DE58/0x44D610/0x44DEC0 are
  presentation and are stubbed. Both sides load the cut-scene scripts: the exe runs Script_loadAll 0x40A240 on
  an AISCRIPT.VIV memory image (0x40A16C stubbed to return it; 112 scripts registered) and the port runs
  Script_loadAll. Without the exe loader its script table stays empty, while the port selects from the data
  table. So the booking scene's random pick (0x46484C) desynchronised the RNG (seed 9 at 45-minute halves,
  tick 12544).

Bugs found by the oracle and fixed, with the exe evidence:
1. player.hpp defaults: kick.kicker, kick.receiver and f248 are -1 (exe memset = null pointer).
2. Team_bindFormationSlots sets team+0x0E (0x49EACE).
3. State004 phase-0 clear test inverted (0x533C95/0x533CC2).
4. Player_chooseRunTarget: self-exclusion is flags22c bit 2, not 0x200 (0x4DB3D4).
5. Motion_rootMotionPre stores the unclamped turn in turnDelta (0x4CACFF).
6. Player_reset 0x4BBA2C always faces the ball. Motion_warpTo head aim uses ECX = look-at.
7. Anim syncStart: the key cap of 6 applies only to non-looping clips (0x50093C/0x500A1F).
8. Kick_execute: take + release only when the kicker is not the possessor (0x4D097B).
9. Player_refreshSpeedCap phase-9 caps (0x4BBE93..0x4BBF26).
10. Null tests on player-id fields: f1b4 and f1e4 used `== 0` where -1 means null.
11. Formation_lerpByMentality operand order: base EBX, delta ECX - EBX (0x4CF618/0x4CF620).
12. Team_attackAi_4D2F24 push-up candidates: the listed conditions select a player instead of skipping
    him (0x4D3486 -> 0x4D340D).
13. Motion_update re-reads the anim flags after Anim_moveStep (0x4CB70C).
14. Player_interceptTarget_542EA0 tests M+0x50/M+0x54 (moveFlags/targetDist), not player+0x50/+0x54.
15. Sim_frame re-reads the possessor after the team updates (0x4552B2).
16. Player_avoidPlayer re-reads *EBX at the end (0x532AE3), so aliased callers see the steered point.
17. Territory percentages are u16 (0x65F43C).
18. State308 first touch compares against angleBall M+0x70, not facing (0x540A4E).
19. State281 zone value is taken for the marked player (EAX at 0x53D9A7).
20. openLofted 0x545FBC: the late branch uses tb - tm (0x54600E).
21. Match_onEvent: only cases 0/7/8/9 run the next sequence at once (EDI on the 0x471003 tail). Fouls and
    offsides queue seq 4 after seq 5/6 (0x470FFE).
22. TeamAI_planAirKick clearance: 0x4DCD5E writes the descent-point-to-mate distance over the kick vector.
23. Player_dropBallAndReset: the keeper goes to state 4 -> 0x200 (0x4BDF0B).
24. The shot-setup globals 0x6731F4..0x67321C existed twice (MatchState and PlayerSystem), and 0x6731F4 (a
    player pointer the exe only zeroes, 0x4BBB3C) was 0 = player 0. So Kick_execute's 0x4D0A20 test armed
    timer 0x673210 whenever player 0 kicked. Now one copy (`w.pl`, -1 = null) and one reset,
    Player_resetShotSetup 0x4BBB3C, used by both callers.
25. Trigger table: registration 0x474C20 sets each handler's active flag. The port started at 0, so the first
    busy query was never busy (seq 4 step 3 at tick 3). Fixed by AIScript in SeqTriggerState.
26. Match_updateRules tail 0x46F92D/0x46FA60: a scripted referee holding the ball (anim+0x37 bit 0x10) queries
    its ball bone (cache bit 2) and calls Ball_setDribblePosition 0x4753DC. This was missing, which showed
    in a booking scene.
27. State20C keeper block (codes 5/6): the rebound kick is Ball_kickWithVelocity with a null kicker and
    ECX = 1 (0x53AF0A..0x53AF19). The port credited the keeper (lastToucher/kickerByTeam).
28. Team_convertTacticsIds: the squad count is capped at 22 (0x65F044; 22 attribute records). A 25-man FE
    roster otherwise bound squad index 23 to a player with zero attributes (runMax 0 -> SIGFPE in
    runFrames_545F54). The FE must still send at most 22 players, with all tactics ids among them
    (reported to FrontEnd3).
29. State186 0x536374 sets byte +0x184 |= 1 through AH (`mov ah,[+0x184]; or ah,1; mov [+0x184],ah`), i.e.
    moveReq bit 0, not 0x100. The walk-off of a substituted player didn't move on the first frame.
30. seq 4 substitution 0x471FD4 fires trigger 0xC once per run of substitutions (0x581050); this was missing.
31. Kick_planToPoint 0x4D0BF0 passes the caller's EDX record unchanged to Kick_plan, which stores
    Math_length(dx, dz) into record[0] (0x4D0DB9). The port planned on a copy, so frameKick_4DD070's give-and-go
    test (frame +0x8C < 0xF0, 0x4DD293) saw the octagonal distance instead of the true length.
32. Kick_plan class 7 volley mask (0x4D1552..0x4D155D): the halving test `cmp edi,4` reads the anim controller
    type loaded at 0x4D0E6C, not the kick kind.
33. Presentation SeqTrigger fires that were missing are now real SeqTrigger_fire calls, so the pending/stamp
    state and World::triggerHook both see them: 0x20 (0x5369A8, 0x5377F2, 0x53843B), 0x16/0x17/0x18 from the
    set-piece aim helpers (0x44C497/0x44C52E only when SetPiece_begin's EBX flag is set, plus 0x44C59B,
    0x44C638, 0x44C651, 0x44C6AF), 0x15 (Match_init in shoot-out mode, 0x454857), 0x26 (seq9 step 12,
    0x47276A), and 0x1F at the end of every Sim_frame (0x455331/0x45540B). 0x1F fires every frame, so it
    adds no Trigger event to w.events.
34. Player_executeKick 0x4E3478 passed maxDist as Kick_plan's useHigh; the exe pushes EBX = DAT_0058CEE8 (0 on
    the non-deferred path, 0x4E361E..0x4E3CDD).
35. Player_switchControl 0x4BD754: a possessor in State188 sends the pick to 0x4522B0 (0x4BD963); the port
    had the test inverted.
36. Player_onBallLost 0x4BF708 calls Player_switchControl with EDX = 1 (manual), not 0 (0x4BF71E).
37. The goal event's game time is computed with MatchClock_toGameSeconds 0x437BF8 (the HUD clock), which writes
    DAT_0057EC24; the port now restores it, since the exe's goal path never calls it.
38. The penalty keeper's take-control chain (0x539E3F / 0x539CD4) uses the offender's controller
    DAT_0065E048, not the victim's.
39. Action 96 (0x4E2F9C, hand the penalty to the next outfield player) runs outside a shoot-out
    (0x4E2FB4 jne); the port required phase 6.
40. Keeper State206 step 1: when the dive animation ends (0x53C0C1) the keeper goes to step 2; only before
    that, with the ball loose off him, is a nearby opponent knocked over (0x53C0C7). The port had the branches
    swapped.
41. Ball_takePossession 0x475194 stores the new possessor (0x4752D0) before calling 0x4BF708 for a keeper
    who lost the ball, so that call's switch and busy-clear see the new possessor.
42. Team_lineUp 0x453628 keeps one position slot for the whole loop ([esp], 0x453667/0x45367B): fkPosition
    0x4CFD00 writes nothing for a player in State18C, so he is sent to the previous player's spot.
Earlier, from the leaf and short-match runs: State300 esi loop reset, fixed.hpp iabs/octLength wrap, the
ball hitPost/hitBar `better()` argument order, and CutScene_play scriptState=4 (0x4644E5).

New: Team_convertTacticsIds 0x49E970. When TeamSheet::tactics supplies a front-end tactics block that still
holds DB ids (byte +2 = 0), it converts the slot tags and taker words to squad indices, as the exe does at
0x49EC09.

## Measured match results (f99-simrun, build RelWithDebInfo)

- Teams 0/1, 4-minute halves, seeds 1..80: all 80 finish both periods (14727..15424 ticks, about 0.1 s each);
  29 have a goal. test_sim_full_match plays seeds 1..16: each must finish with kick-offs, passes and shots, and
  the set as a whole must contain goals, fouls, free kicks, throw-ins, corners and goal kicks. Offsides, cards
  and penalties are only reported (current totals: goal 7, foul 4, offside 2, yellow 1). Seed 1 with
  `--tie-break 1` draws, plays extra time and wins the shoot-out 1-0 (5 periods, 21770 ticks).
- 45-minute halves, seeds 1..30, measured before fixes 34..42 (30 matches, 162278..163836 ticks, about 1 s each). Per match: goals 4.03
  (own goals 0.23; max 10; 2 goalless), shots 189.9, saves 12.8, posts 9.7, crossbars 3.6, corners 7.3,
  throw-ins 22.8, goal kicks 3.8, fouls 2.5, free kicks 2.4, penalties 0.10, offsides 0.47, yellow cards 0.20,
  red cards 0.07, substitutions 2.0, crosses 39.0, headers 22.8, catches 21.9. `pass` (1680/match) and `shot`
  count every executed kick of that kind class (`kickEvent` in kick.cpp: every kind other than
  cross/shot/header/keeper is `pass`). match_end is raised only for decided matches (draws end with period_end 15).
- Determinism: the per-tick hashes of two runs are identical (test_sim_determinism). An ASan+UBSan build
  (build-simharness-asan) reports nothing and gives the same per-tick hashes as the release build: seeds 5/9/15,
  seed 1 with tie-break, and 110 v 103 seed 0, plus a clean 45-minute seed-9 match. Earlier UBSan findings:
  a wrapping `sub` in closestNormal (player_helpers.cpp; now unsigned, same value) and an aiscript list index
  of 75 (fixed by AIScript; the exe list 0x660724 holds 200 entries).
- The earlier first-half stall (teams 110/69, seed 0x1234) is gone: that match finishes after 162164 ticks.
