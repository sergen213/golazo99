# Project status

Full suite: `ctest --test-dir build` → 55/55 pass with `F99_GAME_DIR` set (CD tree), `F99_ORIGINALS_DIR`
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
| Match simulation: exact port; whole `Sim_advance` byte-identical to the exe for 15000 ticks under the unicorn differential oracle; deterministic full matches with restarts, fouls, cards, both periods | test_sim_oracle, test_sim_full_match, test_sim_determinism, `f99-simrun` | `docs/SIMULATION_STATUS.md` |
| Playable match: FE kick-off → 30 Hz sim with live input/rendering/audio/pause → full time → result ingested → back to FE | test_matchplay; offscreen FE run to full time (0-2, tick 20020) | `docs/MATCH_PLAY.md` |
| Cut-scenes (AISCRIPT VM, 139 scripts, script camera), auto replay, instant replay screen, highlight save/load | test_aiscript, test_replay*, test_highlight | `docs/REPLAY_CUTSCENES.md` |
| Front end: 148 screens; friendly, league/cup/custom/Dream League seasons, team management + tactics into matches, transfers, user tables, load/save, original `game%04d.sav` import/export (exe checksum + RefPack accept it under oracle), credits, FE video/music/SFX | test_frontend_* | `docs/FRONTEND.md` |
| Local multiplayer (multiple controllers per side) and UDP lockstep network play (original IPX/serial/modem protocol documented) | test_net, test_net_match, net_two_process | `docs/reverse/NETWORK.md`, `docs/NETWORK_PROTOCOL.md` |
| Performance profiled on this machine (≈0.15 ms CPU / 0.2 ms GPU per frame) | `--perf-report` | `docs/PERFORMANCE.md` |
| Competition engine (all season types) byte-identical to exe under emulator oracle | test_frontend_gameplay | `docs/GAME_MODES.md` |
| Input (keyboard/mouse/gamepad, hot-plug) → exe pad words | test_input | `docs/INPUT.md` |
| Match audio director (traced commentary rules, name stitching, crowd, SFX) | test_match_audio* | `docs/MATCH_AUDIO.md` |
| Game data discovery/validation/ISO extraction/VFS | test_gamedata* | `docs/GAMEDATA.md` |
| Launcher (Qt6), settings, AppImage + portable package | built & smoked outside tree | `docs/INSTALL.md`, `docs/PACKAGING.md` |
| Visual regression vs original captured headless under Wine (research only) | visual_golden | `docs/VISUAL_REGRESSION.md` |

## Partial / open
- Front end: PLYREDIT/TEAMEDIT editor screens, knockout bracket drawing, trophy cut-scene, network start
  from MLTIPLYR, several screens documented as not yet exact (see `docs/FRONTEND.md`).
- Only 4 human controller slots (exe 20).
- Camera director 0x467268 and automatic modes 12..24 are ported (`docs/reverse/MATCH_CAMERAS.md` §3b);
  the simulation does not yet fire triggers 0x15..0x18, 0x1F, 0x20 and 0x26, so set-piece shots stay held
  until those fires exist. Triggers 0xC/0x21/0x24/0x30 are the fade-cut 0x41BC50 (not ported,
  `docs/REPLAY_CUTSCENES.md`), not camera modes.
- Visual: grass tint; name band residual is quantisation/dither (`docs/VISUAL_REGRESSION.md`).
- Chants not implemented; full-match/network/replay performance not profiled.
