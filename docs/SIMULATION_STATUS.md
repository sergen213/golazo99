# Match simulation — reconstruction status

Module `simulation/` (lib `f99_sim`, namespace `f99::sim`): a disassembly port of the FIFA99.EXE v1.1
match simulation. Every function names its exe address in the source. Exe numeric tables are copied
byte-exact with `tools/sim-tables/dump.py` and keep their `// exe 0xADDR` comment. Large data is
loaded from the user's game files: FCDB.DBI, GEN4TBLS.T, AISEQS.TBI and MOAI.VIV.

Status: **f99_sim links** (with `-DF99_SIM_LINKS=ON`; nm over libf99_sim.a shows no unresolved `f99::sim`
symbols, and test_sim_players / test_sim_team / f99-simrun link). Match results (event counts, hash
determinism on a real match) are not recorded here yet. See "Remaining work".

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
| 0x4BB000 RNG, 0x4BAFD8 seed ("ArCaDe" + seed<<25) | `Rng::next/seed` | exact (the exe's match seed comes from the input module's generator 0x466FD0; replays re-seed with seed+12) |
| 0x455930 pitch sizes + derived globals | `Pitch::make` | exact |
| 0x4550C0 Sim_frame | `Sim_frame` | partial: cut-scene script (0x463DD4/0x462824), commentary (0x453E58) and the timed presentation callback list (0x46A7DC) are skipped |
| 0x4DFED4 time-slice dispatch + 0x4DFE80/0x4DFFB8 split list | `Sim_dispatchTimeSlice`, `Sim_initSplitList`, `Sim_scheduleSplit` | exact |
| 0x454ED8 Sim_advance (game speed, low-byte clear, fast-forward bits 0x40/0x80) | `Sim_advance` | exact except presentation triggers |
| 0x454E94 frame stamp, 0x4D02AC possession by third, 0x4560D8 territory | sim.cpp | exact |
| Match_run 0x40A664 / MatchLoop_runPeriod 0x41B480 | `SimRunner` | partial: the caller feeds 30 Hz ticks (dt 0x20000); render interpolation is `renderInterpolation(ms)` |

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
- Commentary and sounds.
- Trigger `[0x581BB0](0x11)` after a cross hits the woodwork.
- Whether the stand walls are enabled: the stadium setup 0x41CEDF is untraced, and `stadiumWalls = 1`.
- An uninitialised stack read in 0x4BA524 when the root finder fails; it is set to 0.

## Kick request pipeline (src/kick.cpp)

Ported by Simulation, exact:
- Kick_clearPending 0x4D0770, Kick_execute 0x4D07B0 (auto curl, mode dispatch, control transfer), Kick_arm 0x4D0BB4.
- Kick_planToPoint 0x4D0BF0, Kick_setRequestParams 0x4D0C68, Kick_plan 0x4D0CFC (all 17 animation classes; tables 0x58B158/0x58B180/0x58B1A8/0x58B1D0), Kick_setAnimParams 0x4D1708.

Not ported:
- **Player_executeKickDeferred 0x4E3380** (pending declaration only).
- **Player_executeKick 0x4E3478** (kick code table, receiver finder 0x4E4D8C, direction kick 0x4E3D88).
- **Player_requestKick 0x4E28CC**.
- **Player_onAnimContact 0x4BDF38**.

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
- They are partial in one respect: cut-scene scripts take zero time. `CutScene_play` only raises 0x66341C and the script engine stays idle, so `CutScene_isReady` returns -1. That is exactly the exe's path when no script is selected.
- Camera, referee movement (0x4CB7FC/0x4CB904 on object 0x66764C), whistles, replay and commentary are dropped.
- Sequences 13/14 wait for the camera to settle (`[0x6676A0] <= 0x20`); without a modelled camera this counts as settled.

Untraced:
- `untraced_Subs_pending_66E586` / `untraced_Subs_next_49F630`: the substitution queue, filled by the IGM/AI substitution system, which is not ported. It is always empty.
- `untraced_CutScene_pickEndScript_46549C`: end-of-game script selection.
- `untraced_Competition_fullTime_46CDE0`.
- The training module 0x46D420..0x46DC00 and the set-piece aim helpers 0x44C3E0/0x44C560/0x44C5B4.
- Referee position 0x667668: `Referee_posI` is still pending.

## Teams, formations, team AI (src/formation.cpp, team.cpp, ai.cpp, team_phase.cpp; formats/gen4tbls)

Ported by SimTeamAI; see its function table in the git history and the header comments. Exact:
- The GEN4TBLS.T parser and `docs/formats/GEN4TBLS.md`.
- Ball zone 0x4CF230, slot binding and caches, formation targets 0x4CF450/0x4CF5F8/0x4CF678, all 22 positioning callbacks 0x58B0B0.
- Team_updateTactics 0x4536A8 and its pickers, Team_updateSupportTargets 0x453B5C, Team_autoMentality 0x451860, Team_lateGameTactics 0x455730.
- Marking and pressing: 0x4D2644, 0x4D2F24, 0x4D35AC, 0x4D2A44, 0x4D39E4, 0x4D3DBC, the offside trap and press 0x4DA3C4/0x4DA670, the phase set-ups 0x452D10…

Untraced:
- `untraced_PlayerAttr_478CBC`.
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
- Commentary-only, deliberately empty: Team_noteTouch_4D61BC (+ 0x504FBC chain), Team_keeperTouch_4D7218.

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
- `untraced_FeTakerIds_52183A`: the front end takes the 9 set-piece taker DB ids from a front-end team struct
  (not the 80-byte FCDB record), and that struct is not loaded. All taker tags start unmatched (0xFF), so
  0x4A0AA0 allocates takers from player attributes.
- `untraced_FeTagConvert_49E970`: the front-end conversion from DB id to squad index is skipped; the tags are already squad indices.
- 0x4A0AA0's man-marking lookup `Team_playerBySquad(opp, 0xFF)` can never match (squad indices are < 22), so f1e8/f1ec stay -1.
- 0x4CF0AC with slot -1 (tag missing from a record) would read 0x58B024 in the exe; the port skips it.
- Commentary-only, not modelled: 0x480570, 0x504FBC, SeqTrigger 0x581050.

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
2. f99-simrun JSON log / per-tick hash / `--input` with `Input_assignController`, tests in tests/sim.cmake, and
   measured match results: not done. No match has been run; there are no event counts or determinism results.
