# fifa99-native

Preservation project: reverse engineering of **EA Sports FIFA 99 (1998, Windows)** and a native
Linux reimplementation (C++26, Vulkan) that runs the original game data supplied by the user.

* No Wine/Proton, no original executable at runtime.
* **No original game content is in this repository.** You must supply your own legally obtained
  FIFA 99 CD/installation. See `docs/LEGAL.md`.

## Layout
| Path | Purpose |
|---|---|
| `core/` | Byte reader, file helpers, logging |
| `formats/` | Parsers for original file formats (spec per format in `docs/formats/`) |
| `tools/` | Standalone research/extraction tools (`f99-*`) |
| `reverse/` | Ghidra scripts and the version-controlled function name map |
| `audio/`, `renderer/`, `platform/`, `input/`, `simulation/`, `gameplay/`, `ui/`, `app/` | Engine modules |
| `tests/` | CTest executables (synthetic fixtures + optional checks against original files) |
| `docs/` | Research, reverse-engineering notes, status |

## Build
```sh
cmake -S . -B build -G Ninja -DF99_GAME_DIR=/path/to/FIFA99/cd-or-install
cmake --build build
ctest --test-dir build
```
`F99_GAME_DIR` is optional; tests that need original files are skipped without it.

Run: `build/app/fifa99 --game-dir /path/to/FIFA99/cd --scene pitch` (window) or add
`--screenshot out.png` for an offscreen render. Renderer design and modes: `docs/RENDERER.md`.

Status: see `docs/STATUS.md`.
