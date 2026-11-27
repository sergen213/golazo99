# Project status (2026-11-01)

Full suite: `ctest --test-dir build` → 36/36 pass with `F99_GAME_DIR` set (CD tree) and
`F99_ORIGINALS_DIR` set. Details per area live in the linked docs.

## Implemented and verified
| Area | Evidence | Doc |
|---|---|---|
| Formats: BIG, RefPack, FSH, FFN, FCDB/FCLG, PCMD, MOAI/ANIM, CMAP, SCHl (PCM/EA-XA/MicroTalk), BNK, speech index, MIDx, CRD, MAD, LAY/VIS/INC, GEN4TBLS, PE | 100% of CD files of each format parse/decode (tests) | `docs/formats/` |
| Tools: inventory, extract, dbexplorer, model-export (glTF), anim-inspect, audio-extract, play, exeinfo, gamedata, ui-render, commentary-sim, visual-regress | run on original data | per-tool README in docs |
| Executable RE: Ghidra project + scripts, ~700 evidence-backed names | `reverse/ghidra/names.csv` | `docs/reverse/` |
| Vulkan 1.3 renderer, SDL3 platform, original/enhanced modes, Hor+ widescreen | validation-clean tests | `docs/RENDERER.md` |
| Match presentation: stadium, pitch lines, kitted skinned animated players, ball, 8 cameras, HUD | `fifa99 --scene match-demo` | `docs/MATCH_RENDERING.md` |
| Front end: 148 screens render; Friendly flow → MatchSetup; options | test_frontend_flow | `docs/FRONTEND.md` |
| Competition engine (all season types) byte-identical to exe under emulator oracle | test_frontend_gameplay | `docs/GAME_MODES.md` |
| Input (keyboard/mouse/gamepad, hot-plug) → exe pad words | test_input | `docs/INPUT.md` |
| Match audio director (traced commentary rules, name stitching, crowd, SFX) | test_match_audio* | `docs/MATCH_AUDIO.md` |
| Game data discovery/validation/ISO extraction/VFS | test_gamedata* | `docs/GAMEDATA.md` |
| Launcher (Qt6), settings, AppImage + portable package | built & smoked outside tree | `docs/INSTALL.md`, `docs/PACKAGING.md` |
| Visual regression vs original captured headless under Wine (research only) | visual_golden | `docs/VISUAL_REGRESSION.md` |

## Partial / blocked
- **Simulation** (`simulation/`): almost all of the match simulation is ported exactly, but `f99_sim`
  does not fully link: `Anim_evalSkeleton` 0x460ACC (and `Anim_poseExtent` 0x4CDD54) remain. Until then
  `f99-simrun`, `test_sim_players`, `test_sim_team` are gated behind `-DF99_SIM_LINKS=ON`.
  **No full match has been run yet; no playable match exists.** See `docs/SIMULATION_STATUS.md`.
- Not wired yet: sim → presentation → audio → input in a playable match scene; front end hand-off of
  `MatchSetup` to a match.
- Front-end controllers missing: season/creators/fixtures/standings/Dream League/team management/
  player & team edit/load-save/highlights/credits; FE video + menu music.
- Original `game%04d.sav` import wrapper; user replay screen / highlight save (auto replay after goals works,
  `docs/REPLAY_CUTSCENES.md`); cut-scenes (RE only); network (IPX) play
  (documented only); chants; visual discrepancies listed in `docs/VISUAL_REGRESSION.md`.
- Performance: profiled on the match scene (`--perf-report`, `docs/PERFORMANCE.md`); full matches
  (half time, extra time, shoot-outs) not profiled yet because the sim does not reach them.
