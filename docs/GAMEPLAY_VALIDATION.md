# Gameplay validation

## 0.11.0 development checks

Use the game [self-test](TESTING.md#game-executable-diagnostics) with a complete installation. Run
`ctest --test-dir build -R 'test_competition_match|test_replay_match|test_net_match|net_two_process' -V`
for the fixture-abandonment, saved-highlight and peer agreement checks. Repeat a seeded match with
`--mode original` and `--mode enhanced` at each fixed `--ball-physics` setting. Compare final hashes
**within** each physics mode, not across the two flight models. A graphics choice is not a physics choice.
The original executable and Windows captures are independent references; a native replay of itself
does not establish parity.

## Historical 0.3.0 evidence

Actual gameplay with the original assets: FIFA 99 Europe CD 1.0 tree (`F99_GAME_DIR`), release build
0.3.0 (`build-release` from `packaging/release.sh`, Release, GCC 16, HEAD f44dfd7 + version bump), AMD
RX 7900 XTX / RADV, 2026-11-27 (all runs and items re-checked for 0.3.0). Evidence files (renders, logs,
WAV — derived from the original data, therefore **not** in git) were written to
`/mnt/2nd4TB/FIFA99/generated/validation/0.3.0/` (0.2.0 evidence: the parent folder). Every command below is reproducible with your own files;
`$G` is the game folder.

## Runs

| Run | Command | Outcome |
|---|---|---|
| **R1** front end → match → front end | `fifa99 --scene frontend --game-dir $G --fe-start LEGALSCR --fe-script 'wait:150;shot:01.png;wait:300;shot:02.png;goto:MATCHSEL;wait:25;shot:03_main_menu.png;clickxy:120,205;wait:25;shot:04_team_select.png;clickxy:575,292;wait:3;clickxy:575,292;wait:3;clickxy:575,292;wait:10;shot:05.png;clickxy:602,467;wait:25;shot:06_stadium.png;clickxy:602,467;wait:25;shot:07_controller.png;click:IC03;wait:60;shot:08.png' --screenshot fe_final.png --match-ticks 0` | screens LEGALSCR → FEVIDEO → MATCHSEL → FTEAM (away team changed Arsenal → AC Milan) → FSTADIUM → FCONTROL; kick-off "mode 2 Manchester Utd v AC Milan, stadium 1"; full match to full time at tick 16816 (clock 5400 s), 1-1, 1043 sim events, 11460 audio cues, state hash c893fde0dbbbab2f (the same sim result with `--no-audio`); back on MATCHSEL |
| **R2** full match offscreen with audio | `fifa99 --scene match --game-dir $G --seed 0x1234 --half 0 --match-ticks 0 --match-shots 300,3000,5990,6000,6030,23420 --screenshot full/m --match-audio full/m.wav --width 1280 --height 960` | Man Utd v AC Milan, 4-min halves; full time at tick 23422, 0-5, 565 sim events, 6913 audio cues, state hash 1723fe4092220692; renders at ticks 300/3000 show stadium, kitted players, referee, ball, HUD (0-1 at 12:55); tick 6000 is black by design: it falls in the ported replay-entry transition 0x40422C → 0x4051B4 (grey fade-out 5990 → three black presents → auto replay of 231 records at tick 6004, fading back in by tick 6030; shots at 5990/6000/6030, as documented in REPLAY_CUTSCENES.md); `m.wav` 768.8 s, 44.1 kHz stereo, RMS > 100 in 769/769 seconds |
| **R3** headless simulation, event log | `f99-simrun --game $G --home 110 --away 69 --seed 7 --half-minutes 10 --json simrun.json` | finished, 2 periods, 36564 ticks, 0-1; events: 403 passes, 34 shots, 6 crosses, 1 header, 3 saves, 5 catches, 1 keeper kick, 3 posts, 4 corners, 1 throw-in, 1 foul, 1 free kick, 1 yellow card, 2 substitutions, 1 goal, kick-offs, period start/end, match end |
| **R4** packages from an empty HOME | `packaging/smoke.sh` with `F99_GAME_DIR` (see TESTING.md), 0.3.0 AppImage + tar.gz | launcher auto-detects `~/Games/FIFA 99`, validates *Europe CD 1.0, playable*; front end and matches render from both the portable archive (original mode) and the AppImage (enhanced, 16:9); match WAV written |
| **T** automated tests on the original data | `ctest` (docs/TESTING.md) | results in TESTING.md |

## Checklist

| # | Item | How it was verified | Result |
|---|---|---|---|
| 1 | Main menu loads | R1 (`03_main_menu.png`, screen MATCHSEL after the legal screen and intro video); `visual_golden` ui_legal/ui_title/ui_match_select vs captures of the original game (SSIM thresholds, docs/VISUAL_REGRESSION.md); `test_frontend_flow` | pass |
| 2 | Team selection works | R1 (`04`/`05`: FTEAM, away side cycled to AC Milan, which the kick-off then used); `visual_golden` ui_friendly_team_select; `test_frontend_flow`, `test_frontend_season` | pass |
| 3 | Match setup works | R1 (FSTADIUM, FCONTROL with the keyboard on the home side, kick-off request carries mode/teams/kits/stadium); `visual_golden` ui_stadium_select/ui_controller_select; `test_matchplay` (setup mapping), `test_frontend_tactics` (team setup block vs exe hash) | pass |
| 4 | Stadium loads | R2/R4 renders (Manchester stadium, stands, boards, pitch lines, goals); `visual_golden` match_* (8 cameras vs original captures); `test_vulkan_assets`, `test_matchrender_demo` | pass |
| 5 | Players render correctly | R2/R4 renders (kits, numbers, faces after the v-flip fix, referee kit and body scale); `test_matchrender_skin`, `test_matchrender_pose`; `visual_golden` | pass |
| 6 | Animations play | R2 renders across ticks and R4 cut-scene (coin toss poses); `test_anim` (every MOAI.VIV/ANIM.BIG clip), `test_sim_skeleton` (exe skeleton evaluation), `test_matchrender_pose` | pass |
| 7 | Ball physics work | R3 (posts, saves, crosses, headers, out-of-play restarts); `test_sim_oracle*`: whole `Sim_advance`, ball included, byte-identical to the executable for 15000–16000 ticks | pass |
| 8 | Passing works | R3: 403 AI passes; human passing: `test_sim_oracle_input1..3` (random human pad words incl. pass/through/lob, byte-identical to the exe), `test_sim_scripted` | pass |
| 9 | Shooting works | R3: 34 shots, 3 saves, 3 posts, 1 goal; human shooting in `test_sim_oracle_input*`, `test_sim_scripted` | pass |
| 10 | Goals are detected | R1 1-1, R2 0-5 (HUD score at tick 3000 shows 0-1), R3 goal event; scoreboard + centre restart after a human goal (docs/MATCH_PLAY.md); `test_sim_full_match` | pass |
| 11 | Goalkeeper behaviour works | R3: 5 catches, 3 saves, 1 keeper kick; keeper states byte-identical under the oracle; `test_sim_oracle_drill3` (keeper drill) | pass |
| 12 | Referee behaviour works | R3: foul → free kick, yellow card, throw-in, corners, kick-offs, period/match end; referee rendered (R2); `test_sim_oracle`, `test_sim_full_match` (16 seeds: fouls, free kicks, throw-ins, corners, goal kicks required; cards reported) | pass |
| 13 | Match clock progresses | R2 clock 5400 s (90:00 game time) at tick 23420, two ticks before full time; R2 HUD 12:55 at tick 3000; `test_matchplay` (`TickClock`, render-rate independence) | pass |
| 14 | Commentary and crowd audio work | R2 WAV (768 s, never silent; 6913 cues from the audio director); R1 11460 cues; `test_match_audio` (rules), `test_match_audio_original` (every speech group decodes), `test_audio_original`, `test_frontend_audio` | pass (offscreen mix; live output device not part of this run) |
| 15 | Match ends correctly | R1/R2 "stopped at … (full time)" after two periods; R3 `match_end`, `finished: true`; R1 returns to MATCHSEL | pass |
| 16 | Results are recorded | `test_matchplay`: full fixture match with a bound human, result ingested into the competition (scorers, cards from events); `test_frontend_season` (season/cup/Dream League flows advance with results); R1 friendly hands back to the front end (friendlies keep no table) | pass |
| 17 | Save/load works | `test_frontend_teamsave` (SAVEGAME/LOADGAME slots, original `game%04d.sav` export/import accepted by the exe checksum + RefPack), `test_frontend_gameplay` (native save round trip, `options.sav` import), `test_highlight` (highlight reels), `test_launcher_ui` (launcher import/backup of original `USER` files) | pass |
| 18 | Local multiplayer works | `test_net_match` (local multi-controller match with virtual SDL gamepads, plus lockstep peers vs a local run), `test_sim_oracle_input2` (two humans on opposite teams) and `input3` (two humans on one team) byte-identical to the exe; `test_input` (keyboard/gamepad → pad words, hot-plug); `net_two_process` (two `fifa99` processes on loopback) | pass (automated; no hands-on session with physical gamepads) |

Not covered by this checklist: the open items in [KNOWN_LIMITATIONS.md](KNOWN_LIMITATIONS.md).
