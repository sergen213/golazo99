# Golazo99 — FIFA 99 Native

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/X4J02COYWB)

Source: <https://github.com/sergen213/golazo99>

Preservation project: reverse engineering of **EA Sports FIFA 99 (1998, Windows)** and a native
Linux and Windows reimplementation (C++26, SDL3, Vulkan) that plays the original game data supplied by the user.

* No Wine/Proton, and the original executable is never needed or read at run time.
* **You need your own legally obtained FIFA 99 CD or installation.** Neither the repository nor
  the packages include original disc files.
* **Licence**: the engine, launcher and tools are free software under the **GNU GPL, version 3 or
  later** ([LICENSE](LICENSE)). This does not cover EA's game files or the restored menu and
  match artwork included in the packages. See [docs/LEGAL.md](docs/LEGAL.md).

## Features (0.12.4)

* **Built-in HD artwork**: select **Enhanced** for restored menu photos and controls, including
  team selection, Options and the pause menu, plus stadium advertising boards and the match HUD.
  Extended backgrounds fill the selected aspect ratio without moving the controls. Names, scores
  and settings stay live. No separate pack is needed. See [local PNG overrides](docs/INSTALL.md#enhanced-menu-artwork).
  **Original** mode is unchanged.

* **Friendly walk-out**: both team names and flags appear as the players enter the stadium.

* **The game**: the original front end (148 screens) with friendlies, Golden Goal, Training drills,
  leagues, cups, custom competitions and the European Dream League; team management, tactics,
  transfers; credits, front-end video, music and sound effects.
* **Match**: the match simulation is a port of the executable, checked byte-for-byte against it under
  an emulator oracle (15000+ ticks, with human input and training drills); stadiums, kitted skinned
  players on the original animation clips, ball, referee, eight cameras, HUD, cut-scenes, auto and
  instant replay, highlight saving; commentary, crowd and effects mixed by a port of the audio director.
* **Multiplayer**: several keyboards/gamepads per side on one PC; UDP lockstep network play on a LAN,
  to a direct address, or over the Internet by join code (automatic UPnP / PCP / NAT-PMP port mapping, STUN public
  address) from the original Multiplayer lobby (browse, host/join, chat; settings kept in settings.ini) or
  the launcher (replaces the original IPX play; serial/modem links are not supported).
* **Saves**: native save slots, options, user tables and highlights; original `USER` saves import.
* **In-game settings**: every graphics setting is on the original Options screen (also in the pause
  menu) and applies at once; weather changed from the pause menu changes the running match.
* **Presentation**: *original* (640×480, pixel-exact 4:3, optional integer/sharp/CRT scaling) or
  *enhanced* (native resolution, widescreen, high-resolution menus, HUD scale, frame limiter, and a lit
  HDR match renderer: editable per-weather lighting rigs with one sky / horizon / ground environment behind the
  ambient light, the visible sky, reflections and ray-traced GI, smooth normals, GTAO/SSAO and contact
  shadows, ray-traced soft shadows and global illumination, rounded player bodies with magnified textures,
  TAA or AMD FSR 3.1 upscaling with frame generation, auto exposure, bloom, replay depth of field, motion
  blur, AgX/ACES tone mapping, grading, HDR10 output, a 3D ball, and Jolt Physics scene effects: cloth goal
  nets that catch the ball and players, sprung corner flags, limb colliders on the animated players, physical
  ball spin, 3D rain and snow that wet the pitch and settle in tracks). Choose gameplay physics independently
  with `--ball-physics original` for the executable-derived simulation or `--ball-physics jolt` for swept contacts
  and spin. The host sets the match physics for all peers. Graphics remain local.
* **Setup and launcher** (Qt 6): the AppImage installs Golazo99 for your user from your CD, ISO/ZIP or
  Windows installation, with an application-menu shortcut; the installed launcher updates itself
  (and can roll back). The launcher finds, validates and extracts game files, and has
  graphics/audio/controls/network settings, saves import and backup, logs and diagnostics.
* **Replaceable referee**: import a rigged glTF (`.glb`/`.gltf`) on the launcher's **Models** page
  (3D viewer, kit variants). The original animations drive it. Imported packs stay local;
  no FIFA 2001 model is bundled ([docs/MODELS.md](docs/MODELS.md)).
* **Tools**: extraction, an asset explorer (texture/font preview, version compare of installs and the
  patch) and an animation inspector (stick-figure GIF/PNG previews, clip compare); see
  [docs/TOOLS.md](docs/TOOLS.md).

What is not done yet: [docs/KNOWN_LIMITATIONS.md](docs/KNOWN_LIMITATIONS.md).

## Install and play

Download [Golazo99 0.12.4](https://github.com/sergen213/golazo99/releases/tag/v0.12.4)
for Linux (AppImage or portable `.tar.gz`) or Windows (`setup.exe` or portable `.zip`).
Check your download against `SHA256SUMS` from the same release before running it.

Add your own files on **Game files** and press **Play**. See [Installation](docs/INSTALL.md)
and [Compatibility](docs/COMPATIBILITY.md).

### Supplying your own game files

The engine reads the data of the **FIFA 99 Europe CD** (other editions are reported as unknown
variants): the CD itself or a copy of it (`DATA/` + `Fifa99.exe`), a Windows installation, or an ISO
image (the launcher extracts its `DATA/` files once to `~/.local/share/fifa99-native/game`, on Windows
`%LOCALAPPDATA%\fifa99-native\game`). The
official patch 1.1 is optional. `fifa99-launcher --validate [PATH]` checks every file against the known
hashes and lists what any missing group of files costs.

## Build

Dependencies (Arch package names): `cmake ninja gcc|clang sdl3 vulkan-headers vulkan-icd-loader shaderc
glslang glm openal libpng zlib openssl libarchive ffmpeg qt6-base qt6-svg` (FFmpeg is optional: front-end
video; Qt 6 is optional: the launcher).

CMake fetches the pinned menu and match artwork at configure time. To build offline, add
`-DF99_MENU_ARCHIVE=/absolute/path/to/golazo99-0.12.3-menus-4k.zip` to the first command
([archive details](docs/PACKAGING.md#menu-artwork)).

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DF99_GAME_DIR=/path/to/FIFA99/cd-or-install
cmake --build build
ctest --test-dir build            # tests that need the original files skip without F99_GAME_DIR
build/app/fifa99 --game-dir /path/to/FIFA99/cd      # the game (front end)
build/launcher/fifa99-launcher
```

Windows builds are cross-compiled from Linux with MinGW-w64 from the same tree:
`packaging/windows/build-windows.sh` (zip + setup.exe; [docs/PACKAGING.md](docs/PACKAGING.md#windows-packagingwindowsbuild-windowssh)).
Packages: `packaging/release.sh` (AppImage, portable tar.gz, Windows zip + setup.exe, SHA256SUMS; [docs/PACKAGING.md](docs/PACKAGING.md)),
`packaging/arch/PKGBUILD`. Tests and how to run them with the originals: [docs/TESTING.md](docs/TESTING.md);
gameplay checklist with results: [docs/GAMEPLAY_VALIDATION.md](docs/GAMEPLAY_VALIDATION.md).

Run `build/app/fifa99 --game-dir "/path/to/FIFA 99" --self-test results.json` to exercise the game
itself, including menus, a match, saves, graphics and local network play. Check each step's `status`;
unsupported hardware features are not passes. See [Testing](docs/TESTING.md).

## Layout

| Path | Purpose |
|---|---|
| `core/`, `formats/`, `assets/` | Byte reader, logging; parsers for every original file format (specs in `docs/formats/`); game-file discovery, validation, ISO extraction |
| `simulation/`, `gameplay/` | Match simulation port; game modes, competitions, team management, saves |
| `ui/`, `presentation/`, `renderer/`, `audio/`, `input/`, `platform/`, `net/` | Front end, match presentation, Vulkan renderer, audio, input, SDL3 platform, network play |
| `app/` | `fifa99` executable |
| `config/`, `launcher/`, `packaging/` | Shared settings, Qt launcher, install rules and packages |
| `tools/` | Research, extraction, asset-explorer and animation-inspector tools (`f99-*`, [docs/TOOLS.md](docs/TOOLS.md)) |
| `reverse/` | Ghidra scripts, evidence-backed function names, emulator oracles |
| `tests/` | CTest executables (synthetic fixtures + checks against original files) |
| `docs/` | Research, format specs, reverse-engineering notes, status ([docs/STATUS.md](docs/STATUS.md)) |

Changes: [CHANGELOG.md](CHANGELOG.md). Contributing: [CONTRIBUTING.md](CONTRIBUTING.md).
