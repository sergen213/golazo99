# Packaging and releases

The public release includes the Linux AppImage and portable archive, Windows setup and ZIP,
and `SHA256SUMS`. The Arch recipe uses system libraries. The bundled dependencies still have
open [source, signing and licence checks](LEGAL.md). The publication of 0.11.0 was a maintainer
exception, not clearance for automatic releases.
Never redistribute older local 0.10.0 archives that included FIFA 2001 files.

The shared CMake install stages `fifa99`, `fifa99-launcher` (Qt 6 Widgets), `golazo99-setup`,
licences, ten lighting presets, restored menu and match artwork and platform integration files. `packaging/assets.sha256` lists
the reviewed project artwork and presets. CMake verifies their hashes at install time; change
this list only when reviewing intentional project asset changes. Never glob `assets/` or
bundle `assets/models/`, extracted game data or local overrides. Personal packs stay local
([MODELS.md](MODELS.md)); a stale installation is not a release staging tree.

## Menu artwork

At configure time CMake fetches the pinned [golazo99-0.12.3-menus-4k.zip](https://github.com/sergen213/golazo99/releases/download/v0.12.3/golazo99-0.12.3-menus-4k.zip)
and caches it as `<build>/packaging/menus-4k.zip`. For an offline configure, supply the ZIP
without unpacking it:

```sh
cmake -S . -B build -G Ninja -DF99_MENU_ARCHIVE=/absolute/path/to/golazo99-0.12.3-menus-4k.zip
```

Packages include the following PNGs under `usr/share/fifa99-native/ui/`:

- `LEGALSCR`, `TITLE`, `MATCHSEL`: 110 layers for the three English screens.
- `SCENES`: 65 menu photos, each in wide and tall formats. `SPRITES`: 4× menu graphics.
- `STADIUM`: 13 advertising boards. `HUD`: 17 match graphics.

CMake checks the PNGs against `packaging/menus.sha256`. Only the manifest is stored in the
source tree, not the artwork. There is no runtime download.
The artwork is proprietary; checksums verify content, not [redistribution rights](LEGAL.md).

## Layout

| Path | Content |
|---|---|
| `config/` | `f99_config`: `settings.ini` model, parser, atomic save, migration (used by game + launcher) |
| `launcher/` | `fifa99-launcher` (`f99_launcher_ui` library + `main.cpp`); built only when Qt 6 Widgets is found |
| `packaging/CMakeLists.txt` | install rules: `bin/`, `share/applications`, `share/icons/hicolor`, `share/metainfo`, `share/licenses/fifa99-native`; `INSTALL_RPATH=$ORIGIN/../lib` |
| `packaging/icons/hicolor/` | original icon (SVG, CC0, drawn for this project) + PNG renders 16–512 px (`rsvg-convert -w N -h N`) |
| `packaging/linux/` | `io.github.fifa99native.Launcher.desktop`, `io.github.fifa99native.Game.desktop`, `…Launcher.metainfo.xml`, `deploy.sh` |
| `packaging/appimage/` | `build-appimage.sh`, custom `AppRun` (Setup by default, installed launcher if present; `--launcher` runs the bundled launcher, `fifa99` the game) |
| `packaging/portable/` | `build-portable.sh`, `run.sh` (installed as `./fifa99-launcher`, symlinked as `./fifa99`) |
| `packaging/arch/PKGBUILD` | `fifa99-native-git`, builds from git (`F99_SOURCE`, `F99_BRANCH` override the clone) |
| `packaging/windows/` | Windows cross build: `sysroot.sh` (MSYS2 ucrt64 prefix + minimal FFmpeg in `build-win-deps`), `mingw-w64.cmake` (toolchain), `windows.cmake` (icon, manifest, version resource), `build-windows.sh` (zip + NSIS setup.exe), `golazo99-setup.nsi`, `README-windows.txt` |
| `packaging/release.sh` | full release |
| `.github/workflows/release.yml` | manual dispatch (Arch container); a `v*` tag as the selected ref enables publication |

## Bundling (`packaging/linux/deploy.sh`)

1. `cmake --install <build> --prefix /usr` into an AppDir (`DESTDIR`).
2. Copy the Qt plugins the launcher needs into `usr/plugins` (platforms `xcb`, `wayland`,
   `offscreen`; `xdg-shell`; `bradient` decorations; SVG icon engine + image format;
   compose input context; OpenSSL TLS) and write `usr/bin/qt.conf` (`Prefix=..`, `Plugins=plugins`).
3. `linuxdeploy` copies dependencies of the three executables and those plugins into `usr/lib`
   and rewrites RPATHs to `$ORIGIN`-relative paths. `--exclude-library 'libvulkan.so*'` keeps the
   host loader; linuxdeploy's own exclude list keeps glibc, libGL/EGL and the X11/Wayland core libs
   on the host. SDL3 loads X11/Wayland/PipeWire/PulseAudio at run time from the host as usual.
4. Third-party licence texts go to `usr/share/licenses/fifa99-native/third-party`.

The AppImage is made with `linuxdeploy-plugin-appimage` directly to retain exclusions. The portable
archive is the same tree without the AppImage-specific top-level files, plus run scripts.

## Windows (`packaging/windows/build-windows.sh`)

One source tree: the Windows build is the same CMake project cross-compiled with MinGW-w64 (Arch
`mingw-w64-gcc`) against an MSYS2 ucrt64 prefix that `sysroot.sh` unpacks with a rootless pacman
(SDL3, OpenAL Soft, libarchive, libpng, OpenSSL, Qt 6, Vulkan headers/loader import library, NSIS), plus an
FFmpeg built with only the EA MAD decoder and swscale. **Trust limitation:** `sysroot.sh` currently
disables pacman signature checks and does not authenticate the downloaded FFmpeg source. Do not
treat this cache or a newly bootstrapped prefix as verified. External distribution requires a fresh
build from pinned, authenticated packages and [verified FFmpeg sources](https://ffmpeg.org/download.html).
The Linux CI bootstrap also downloads moving `continuous` linuxdeploy tools; record and authenticate
the exact tools and runtime for a release. Platform code sits behind `#ifdef _WIN32` in the
shared files (`net/src/sock.cpp` for Winsock, `platform/` for `%APPDATA%`/`%LOCALAPPDATA%`, the launcher's
installer for junctions, `.lnk` shortcuts and the Apps & features entry).

1. Configure/build `build-win-release` with `-DCMAKE_TOOLCHAIN_FILE=packaging/windows/mingw-w64.cmake`
   (`TESTS=1`: run the suite under Wine in its own prefix; Vulkan validation is off there, Wine exposes no layers).
2. `cmake --install --strip` into `stage/golazo99-<ver>-windows-x64/usr` (the same `usr/bin` layout as Linux, so
   install/update code is shared), the Qt plugins (`qwindows`, `qmodernwindowsstyle`, `qschannelbackend`), `qt.conf`,
   and the DLL closure of every executable and plugin from the prefix (system DLLs and `vulkan-1.dll` excluded).
3. `golazo99-<ver>-windows-x64.zip`, then `golazo99-<ver>-windows-x64-setup.exe`: an NSIS wrapper (built with
   MSYS2's `makensis` under Wine) that unpacks `usr` to a temporary folder and runs `golazo99-setup.exe` from it.

`release.sh` runs it after the Linux packages (`SKIP_WINDOWS=1` leaves it out, `WINDOWS_TESTS=1` adds the Wine
test run) and lists both Windows files in `SHA256SUMS`. The launcher's updater downloads
`golazo99-<ver>-windows-x64.zip`: that asset name is part of the update contract, like the Linux ones.

## Commands

```sh
packaging/appimage/build-appimage.sh      # -> dist/golazo99-<ver>-x86_64.AppImage
packaging/portable/build-portable.sh      # -> dist/golazo99-<ver>-x86_64.tar.gz
packaging/release.sh                      # clean build, ctest, both platforms, dist/SHA256SUMS
packaging/smoke.sh [dist]                 # smoke test of the packages from an empty HOME (below)
.github/scripts/package.sh                # validation + release.sh + smoke.sh (what CI runs)
```

Variables: `BUILD_DIR` (default `build-release`), `OUT_DIR` (default `dist`), `SKIP_BUILD=1`
(reuse the build), `VERSION` (default: `project(... VERSION)` in `CMakeLists.txt`), `F99_GAME_DIR`
(release.sh: enables the tests that need original files), `LINUXDEPLOY`, `QTPATHS`/`QT_PLUGIN_DIR`.
Use dedicated scratch paths for `BUILD_DIR` and `WINDOWS_BUILD_DIR` (default `build-win-release`):
a clean release removes those build directories. Set `CMAKE_BUILD_PARALLEL_LEVEL` for the build,
`CTEST_PARALLEL_LEVEL` for tests (default 2), `TMPDIR` for smoke scratch. Use a new `OUT_DIR`;
CI rejects extra release artifacts rather than uploading old versions alongside the manifest.
Tools: cmake, ninja, Python 3.11+, bsdtar for ZIP inspection, `linuxdeploy` and `linuxdeploy-plugin-appimage` (in `PATH` or
`~/.local/bin`). Without FUSE, run them with `APPIMAGE_EXTRACT_AND_RUN=1`.

## Release process

1. Bump `project(fifa99native VERSION x.y.z)`, add a `<release>` to the metainfo, the `pkgver` of the
   PKGBUILD and a CHANGELOG.md entry.
2. `.github/scripts/package.sh` locally (validates the desktop entries, metainfo and PKGBUILD, runs
   `packaging/release.sh`, then `packaging/smoke.sh`); with `F99_GAME_DIR` the original-data tests and the
   game-file part of the smoke test run too.
3. Before publishing bundled binaries, resolve the outstanding checks above, verify all target packages and obtain explicit
   approval. A tag push alone does not publish. The manual GitHub workflow can publish tagged
   builds; CI's `package` job uploads artifacts, not a GitHub release. If a CI machine lacks
   MinGW-w64 or Wine the script skips Windows; a Linux-only run does not verify Windows.

### Smoke test (`packaging/smoke.sh [DIST]`)

Runs in fresh scratch space with an empty `HOME` and no XDG path overrides:

1. Check that `SHA256SUMS` covers one Linux pair and, if present, a Windows pair at the same
   version. Verify the SHA-256 digests. Check the extracted AppImage, tarball and Windows ZIP
   against the same payload and dependency policy used before packaging. NSIS embeds the checked
   ZIP staging tree; the checksum is not a test of the installer on Windows.
2. Check Linux executable and plugin dependencies, including bundled SDL3, OpenAL, libarchive,
   FFmpeg and Qt Widgets. The Vulkan loader must come from the host.
3. `fifa99-launcher --version`, `--self-test` (portable and AppImage), `fifa99 --help`.
4. Install from the AppImage, verify the settings, menu entry and installed launcher, uninstall
   and check that the referenced game folder survives.
5. With `F99_GAME_DIR` (your files): linked as `~/Games/FIFA 99`, the launcher's self-test must
   auto-detect it and `fifa99-launcher --validate` must report it playable; then, through the settings
   file only, the portable `fifa99` renders the front end and a 900-tick match with its audio mixed to
   WAV, and the AppImage's `fifa99` a match in enhanced 16:9. `SMOKE_KEEP=DIR` keeps the
   renders.

0.3.0 result: see [TESTING.md](TESTING.md#latest-results).

For the glibc and CPU requirements see [COMPATIBILITY.md](COMPATIBILITY.md).

### Licences in the packages

`usr/share/licenses/fifa99-native/` includes project terms, installation and model instructions,
the asset manifest and static dependency notices. For bundles `bundle-notices.py` records the
actual library and plugin closure in `third-party/libraries.json`, with per-package notices.
`check-payload.py` rejects unexpected files, out-of-tree links, missing notices or library
hash mismatches. The Arch PKGBUILD uses system libraries instead.

## Tests

`test_packaging` stages both install layouts with private files present, checks that they stay
outside the payload, and rejects injected files and a changed default. `test_launcher_ui` uses a
local release server and archive fixture: a bad download must leave the old version active;
a valid retry must support rollback and retain the user's settings, saves and imported model
after uninstall. These are not live GitHub update or real Windows tests.

`tests/launcher.cmake`: `test_config` (settings model), `test_launcher_ui` (drives every page
offscreen: add + extract a synthetic ISO, validate, rebind keys with live key events, network host
command line, import original options/highlights/team tables and back them up, save settings, Play
starts the front end; `F99_UI_SHOTS=<dir>` writes page screenshots), `test_launcher_selftest`
(`fifa99-launcher --self-test` with isolated XDG directories), `test_launcher_validate`
(`--validate $F99_GAME_DIR`, with game files only).

## Why there is no Flatpak

The goal lists Flatpak as optional. Distribution is covered by the AppImage, the portable archive and
the Arch PKGBUILD. Flatpak's sandbox would need these holes opened:

- filesystem access to the user's own game files, which can be anywhere: a mounted CD, an ISO, or an
  old Windows install;
- UDP broadcast on the LAN, for host discovery in network play;
- the launcher starting the game executable.

With those permissions the sandbox would protect very little, and every runtime update would need its
own round of testing. A Flatpak manifest can be added later if there is demand. Nothing in the build
prevents one: the install rules are relocatable (see Layout).
