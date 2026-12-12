# Testing

All tests are CTest entries registered per area in `tests/<area>.cmake`. A test that needs something
that is not there (original game files, the original executable, unicorn, a Vulkan device,
numpy/Pillow) exits 77 and is reported as *skipped*, never as passed.

## Running

```sh
# without game data (what CI runs): synthetic fixtures only
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

# with your own original files
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DF99_GAME_DIR=/path/to/FIFA99-CD \               # CD tree or Windows install: every original-data test
      -DF99_ORIGINALS_DIR=/path/to/workspace \          # test_gamedata_original (iso/extracted, rip, patch, ISO zip)
      -DF99_ORACLE_PYTHON=/path/to/venv/bin/python      # unicorn + pefile: the executable oracles
cmake --build build
F99_ORIGINALS_DIR=/path/to/workspace QT_QPA_PLATFORM=offscreen ctest --test-dir build -j8
```

The emulator oracles (`test_sim_oracle*`, `test_frontend_audio`, competition checks) run the user's
unpacked retail `FIFA99.EXE` (sha1 115cd207…) under unicorn; it is found through `F99_ORIGINALS_DIR`
(`original/rip/FIFA_99/FIFA99.EXE`) or `F99_EXE`. Sanitizers: `-DF99_SANITIZE=ON` (ASan/UBSan).
`F99_UI_SHOTS=<dir>` makes `test_launcher_ui` save page screenshots; `tools/visual-regress` writes
side-by-side reports against the original captures (docs/VISUAL_REGRESSION.md).

### CI jobs locally

The CI workflows (`.github/workflows/ci.yml`, `release.yml`) only call `.github/scripts/*`, so the
same steps run in the same container locally:

```sh
docker run --rm --privileged -v "$PWD:/src:ro" archlinux:latest bash -c '
  cp -r /src /w && cd /w && .github/scripts/deps.sh build lint package &&
  .github/scripts/lint.sh format &&                      # clang-format (.github/clang-format-files.txt)
  .github/scripts/build-test.sh gcc && .github/scripts/build-test.sh clang &&   # ASan/UBSan, lavapipe
  .github/scripts/lint.sh tidy build-ci-clang &&         # clang-tidy subset
  useradd -m b && chown -R b . && su b -c ".github/scripts/package.sh"'      # validate, package, smoke
.github/scripts/no-original-assets.sh                   # on a full clone: checkout + history scan
```

* **clang-format** checks the files listed in `.github/clang-format-files.txt` (the formatted part of
  the tree; add files when formatting them).
* **clang-tidy** runs clang-analyzer core/C++/dead-store and selected bugprone/performance/misc checks
  as errors on `core formats assets audio platform config input renderer net launcher app`. The
  exact-port modules (simulation, gameplay, ui, presentation) are excluded: they mirror the
  executable's register-level code, whose dead stores and guarded divisions the analyzer reports.
* **Packaging** validates the desktop entries (`desktop-file-validate`), the AppStream metainfo
  (errors fatal), the PKGBUILD (`makepkg --printsrcinfo`, `namcap`), builds the AppImage, the
  portable archive and SHA256SUMS, and runs `packaging/smoke.sh` (docs/PACKAGING.md).

## Automated tests

| Test | Checks | Needs |
|---|---|---|
| test_core, test_big_refpack | byte reader, BIGF archives, RefPack (de)compression; every BIG on the CD | — / game |
| test_pe | PE parser, version resources; the original executable | exe |
| test_fsh, test_ffn, test_fcdb | FSH/SHPI textures, FNTF fonts, FCDB database + FCLG strings: every CD file | game |
| test_pcmd, test_anim | PCMD/CMAP models; every MOAI.VIV/ANIM.BIG clip, rig and poses | game |
| test_gen4tbls | GEN4TBLS formation tables | game |
| test_audio_synthetic, test_audio_original, test_audio_mixer | SCHl/EA-XA/MicroTalk/BNK/speech/MIDx/CRD/MAD (synthetic and every CD stream), OpenAL mixer on a loopback device | — / game |
| test_layout, test_ui | LAY/VIS/INC layouts, FEMSG symbols, screen loading/drawing, hi-res composite | game |
| test_gamedata, test_gamedata_iso, test_gamedata_original | install discovery, manifest validation, safe ISO extraction, layered VFS; the real CD tree, rip, patch and ISO zip | — / originals |
| test_config, test_launcher_ui, test_launcher_selftest, test_launcher_validate | settings model; launcher pages driven offscreen (ISO extract, validate, graphics, key rebinding, network command line, save import/backup, Play); `--self-test`; `--validate` | — / game |
| test_input | keyboard/mouse/gamepad → exe pad words, hot-plug | — |
| test_match_audio, test_match_audio_original | audio director rules; every speech group on the CD | — / game |
| test_frontend_gameplay, test_frontend_flow, test_frontend_season, test_frontend_teamsave, test_frontend_tactics, test_pause_screens, test_options_graphics, test_frontend_audio | competitions, transfers, options and saves; scripted friendly/season/cup/Dream League flows; SAVEGAME/LOADGAME + original save export/import; team setup vs exe hashes; pause screens; FOPTION / PMOPTION graphics pages with a fake host; jukebox RNG vs the oracle | game (+ exe) |
| test_aiscript, test_highlight, test_replay, test_replay_match | cut-scene VM, highlight reels, replay ring buffer, replays in matches | — / game |
| test_matchplay, test_matchrender_pose, test_matchrender_skin, test_matchrender_math, test_matchrender_demo, test_weather | playable-match glue, result ingestion, render-rate independence; poses, GPU skinning, camera math, offscreen match demo, weather particles | — / game, Vulkan |
| test_net, test_net_match, net_two_process, net_frontend_two_process_direct/_lan | lockstep protocol (loss/duplication/reordering); local multi-controller match with virtual gamepads and lockstep peers vs a local run; two `fifa99` processes on loopback, from the command line and from the front end's lobby (direct and LAN) | — / game, Vulkan |
| test_sim_core, test_sim_players, test_sim_team, test_sim_skeleton | fixed-point, trig, RNG; player/team/skeleton modules vs exe arithmetic | — / game |
| test_sim_determinism, test_sim_full_match, test_sim_scripted, test_sim_training | repeatable per-tick hashes; 16 full matches (goals, fouls, set pieces); scripted human input; training drills | game |
| test_sim_oracle, _drill0..3, _input1..3, _inputdrill | the whole simulation tick byte-identical to the executable under unicorn (AI match, 4 drills, human input on one/two controllers per team) | game, exe, unicorn |
| test_platform_paths, test_renderer_layout | XDG paths; pillarbox/Hor+ layout, FOV, sprite batching | — |
| test_vulkan_offscreen, test_vulkan_resources, test_vulkan_assets, fifa99_window_smoke | headless rendering pixel checks (plus runtime settings changes between frames), resource lifetimes, original-asset scenes, window path with swapchain recreation/fullscreen toggles and runtime graphics changes (`--smoke`); all with validation layers, failing on any message | Vulkan (+ game) |
| test_tools, tool_explorer_view/_term/_ls, tool_anim_render_gif/_png, tool_anim_compare(_self) | GIF encoder (decoded back by an independent LZW decoder), ANSI preview, contact sheet, tree/BIG version compare; CD vs official patch folder; `f99-asset-explorer` and `f99-anim-inspect` CLIs on original files ([TOOLS.md](TOOLS.md)) | — / game (+ originals) |
| visual_golden | golden renders of front-end screens and the 8 match cameras (decoded-pixel hashes) | game, Vulkan, numpy/Pillow |

Gameplay checklist with results: [GAMEPLAY_VALIDATION.md](GAMEPLAY_VALIDATION.md).

## Game executable diagnostics

`F99_GAME_DIR=/path/to/game build/app/fifa99 --self-test results.json` runs inside the actual game,
independently of `fifa99-launcher --self-test`. It uses temporary save data and loopback UDP.
A missing game database or failed check returns nonzero, as does failure to write the report.
The version 1 JSON contains `steps` with `step`, `passed`, `status` and `detail`, and a `failures` count.
Only `passed` denotes a successful observation. `unsupported` is a capability gap, not a successful
hardware test; `missing` denotes a required dependency. The test uses a fixed profile matrix rather
than treating the current graphics preferences as coverage.

Run `ctest --test-dir build -R '^game_self_test$' -V` to check report contents, failure exits and the
real-data run. For the longer renderer lifecycle check use
`F99_SCENE_CYCLES=100 ctest --test-dir build -R '^test_matchrender_demo$' -V`.
Keep the Windows oracle, visual comparisons, sanitizers and install/rollback checks separate: passing
the game diagnostics does not establish compatibility on another machine.

## Historical results

2026-11-27, release 0.3.0 (HEAD f44dfd7 + version bump; CachyOS, GCC 16, RX 7900 XTX RADV):

| Run | Result |
|---|---|
| `.github/scripts/package.sh` → `packaging/release.sh` (fresh Release configure with `F99_GAME_DIR`, `F99_ORIGINALS_DIR`, `F99_ORACLE_PYTHON`) | **80/80 pass**, nothing skipped (9 unicorn oracle tests, 8 tools tests included), 188 s; desktop entries, metainfo (one warning: no homepage URL), PKGBUILD valid; AppImage + tar.gz + SHA256SUMS built |
| `packaging/smoke.sh` (empty HOME, user files) | pass: checksums, bundled libraries, self-tests, discovery of `~/Games/FIFA 99`, *Europe CD 1.0 (cd-tree), playable*, front-end + 900-tick match render with WAV (portable, original mode), AppImage match in enhanced 16:9 |
| CI scripts in `archlinux:latest` (Docker), no game data | format: 30 files clean; GCC + ASan/UBSan: 71/71 pass (51 skipped: game data/exe/unicorn); Clang + ASan/UBSan: same; clang-tidy subset: 52 files clean; package job: validation, 71/71, packages, smoke test pass |
| `no-original-assets.sh` | clean (checkout and the full history, 42 commits) |
| Gameplay checklist | 18/18 re-checked on the 0.3.0 release build ([GAMEPLAY_VALIDATION.md](GAMEPLAY_VALIDATION.md)) |

Packages (GPL-3.0-or-later) in `/mnt/2nd4TB/FIFA99/generated/packages/`:

| File | SHA-256 |
|---|---|
| `fifa99-native-0.3.0-x86_64.AppImage` | `cbc142c1c187b6d67aa9be9f295eeb2ab56a73bf419ae978a845b433ac6b239d` |
| `fifa99-native-0.3.0-x86_64.tar.gz` | `d5e11657e2a964eac8ddd55855d61b9cde92590a67d08c12b38239e2e0c9bf10` |

Previous release 0.2.0 (2026-11-26): 70/70 with the originals; AppImage `820a543c…48d6f1`, tar.gz
`b6af0184…a64a9` (`SHA256SUMS-0.2.0`).
