# Project status

Full suite: `ctest --test-dir build` → 80/80 pass (2026-11-27) with `F99_GAME_DIR` set (CD tree), `F99_ORIGINALS_DIR`
set and `F99_ORACLE_PYTHON` pointing at a Python with unicorn + pefile (otherwise `test_sim_oracle`
skips). Details per area live in the linked docs.

## Implemented and verified
| Area | Evidence | Doc |
|---|---|---|
| Formats: BIG, RefPack, FSH, FFN, FCDB/FCLG, PCMD, MOAI/ANIM, CMAP, SCHl (PCM/EA-XA/MicroTalk), BNK, speech index, MIDx, CRD, MAD, LAY/VIS/INC, GEN4TBLS, PE | 100% of CD files of each format parse/decode (tests) | `docs/formats/` |
| Tools: inventory, extract, dbexplorer, model-export (glTF), anim-inspect, audio-extract, play, exeinfo, gamedata, ui-render, commentary-sim, visual-regress | run on original data | per-tool README in docs |
| Executable RE: Ghidra project + scripts, ~700 evidence-backed names | `reverse/ghidra/names.csv` | `docs/reverse/` |
| Vulkan 1.3 renderer, SDL3 platform, original/enhanced modes, Hor+ widescreen | validation-clean tests | `docs/RENDERER.md` |
| Match presentation: stadium, pitch lines, kitted skinned animated players, ball, 8 cameras, HUD, RGB565 original mode | `fifa99 --scene match`, visual_golden | `docs/MATCH_RENDERING.md` |
| Match simulation: exact port; whole `Sim_advance` byte-identical to the exe for 15000 ticks under the unicorn differential oracle, including human input on one/two controllers per team and training drills; deterministic full matches with restarts, fouls, cards, both periods | test_sim_oracle*, test_sim_full_match, test_sim_determinism, `f99-simrun` | `docs/SIMULATION_STATUS.md` |
| Playable match: FE kick-off → 30 Hz sim with live input/rendering/audio/pause → full time → result ingested → back to FE | test_matchplay; offscreen FE run to full time (1-1, tick 16816; docs/GAMEPLAY_VALIDATION.md R1) | `docs/MATCH_PLAY.md` |
| Cut-scenes (AISCRIPT VM, 139 scripts, script camera), auto replay, instant replay screen, highlight save/load | test_aiscript, test_replay*, test_highlight | `docs/REPLAY_CUTSCENES.md` |
| Front end: 148 screens; friendly, league/cup/custom/Dream League seasons, team management + tactics into matches, transfers, user tables, load/save, original `game%04d.sav` import/export (exe checksum + RefPack accept it under oracle), credits, FE video/music/SFX | test_frontend_* | `docs/FRONTEND.md` |
| Local multiplayer (multiple controllers per side) and UDP lockstep network play from the MLTIPLYR lobby or `--net-host/--net-join` (original IPX/serial/modem protocol documented) | test_net, test_net_match, net_two_process, net_frontend_two_process_* | `docs/reverse/NETWORK.md`, `docs/NETWORK_PROTOCOL.md` |
| Performance profiled on this machine: match frame (≈0.15 ms CPU / 0.2 ms GPU), whole matches incl. extra time + shoot-out and 90 minutes (≈5 µs sim per tick, no leak), commentary/live audio, loopback lockstep, replays, front end at 4K | `--perf-report` | `docs/PERFORMANCE.md` |
| Competition engine (all season types) byte-identical to exe under emulator oracle | test_frontend_gameplay | `docs/GAME_MODES.md` |
| Input (keyboard/mouse/gamepad, hot-plug) → exe pad words | test_input | `docs/INPUT.md` |
| Match audio director (traced commentary rules, name stitching, crowd, SFX) | test_match_audio* | `docs/MATCH_AUDIO.md` |
| Game data discovery/validation/ISO extraction/VFS | test_gamedata* | `docs/GAMEDATA.md` |
| Launcher (Qt6), settings, AppImage + portable package | built & smoked outside tree | `docs/INSTALL.md`, `docs/PACKAGING.md` |
| Visual regression vs original captured headless under Wine (research only) | visual_golden | `docs/VISUAL_REGRESSION.md` |

## Partial / open
- Match audio is the sim's commentary sink (`DirectorSink`, `docs/MATCH_AUDIO.md` "Commentary sink"): one rand
  stream (w.rand2) shared with the sim detectors, exact speech duck / channel factor, cents → rate table, camera
  listener / pan for ball sounds, kick / thud / bounce / substitution sounds, carrier naming 0x505268, chants,
  crowd functions, the SND crowd mixer, the AI-script sound event 0x463004, score-line / clock / shoot-out /
  kick-off / period-end speech and the say() deferral 0x667368. Decision data (INF / OFF / AUDSFX / stream
  headers) is separate from samples, so `--no-audio` or no device leaves the match unchanged. The pre-match summary
  0x46B7F4 is ported; the statics 0x582E44..0x582E50 live per app run. The SND ±1 level slide is OpenAL's.
- Grass/kit colours in 3D are bluer than the Wine capture although every traced step matches
  (`docs/MATCH_RENDERING.md` "Grass tint").
- Fade-cut 0x41BC50, weather particles 0x421F70/0x4221A4 and shadow levels 0/1 are ported; night floodlights
  have no extra flare code (`docs/REPLAY_CUTSCENES.md`, `docs/MATCH_RENDERING.md`).
- Network: tick clocks start together after the match-start barrier (exe 0x40A75F); loopback host latency
  6.6 ms, client 22 ms (`docs/PERFORMANCE.md`). Serial / modem transports are not supported (UDP only).
