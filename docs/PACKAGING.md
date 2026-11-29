# Packaging and releases

Shipped artifacts: the game `fifa99`, the launcher `fifa99-launcher` (Qt 6 Widgets), desktop
entries, AppStream metainfo, the project icon, and licence texts. **Never** game data, the original
executable, `FIFA99.ICO` or any EA logo: `packaging/linux/deploy.sh` refuses to package `*.BIG`,
`*.FSH`, `*.DBI`, `FIFA99.EXE`, `FIFA99.ICO`, and it also refuses a bundled Vulkan loader.

## Layout

| Path | Content |
|---|---|
| `config/` | `f99_config`: `settings.ini` model, parser, atomic save, migration (used by game + launcher) |
| `launcher/` | `fifa99-launcher` (`f99_launcher_ui` library + `main.cpp`); built only when Qt 6 Widgets is found |
| `packaging/CMakeLists.txt` | install rules: `bin/`, `share/applications`, `share/icons/hicolor`, `share/metainfo`, `share/licenses/fifa99-native`; `INSTALL_RPATH=$ORIGIN/../lib` |
| `packaging/icons/hicolor/` | original icon (SVG, CC0, drawn for this project) + PNG renders 16–512 px (`rsvg-convert -w N -h N`) |
| `packaging/linux/` | `io.github.fifa99native.Launcher.desktop`, `io.github.fifa99native.Game.desktop`, `…Launcher.metainfo.xml`, `deploy.sh` |
| `packaging/appimage/` | `build-appimage.sh`, custom `AppRun` (launcher by default, `AppImage fifa99 …` runs the game) |
| `packaging/portable/` | `build-portable.sh`, `run.sh` (installed as `./fifa99-launcher`, symlinked as `./fifa99`) |
| `packaging/arch/PKGBUILD` | `fifa99-native-git`, builds from git (`F99_SOURCE`, `F99_BRANCH` override the clone) |
| `packaging/windows/` | Windows cross build: `sysroot.sh` (MSYS2 ucrt64 prefix + minimal FFmpeg in `build-win-deps`), `mingw-w64.cmake` (toolchain), `windows.cmake` (icon, manifest, version resource), `build-windows.sh` (zip + NSIS setup.exe), `golazo99-setup.nsi`, `README-windows.txt` |
| `packaging/release.sh` | full release |
| `.github/workflows/release.yml` | tag `v*` → release job (Arch container) |

## Bundling (`packaging/linux/deploy.sh`)

1. `cmake --install <build> --prefix /usr` into an AppDir (`DESTDIR`).
2. Copy the Qt plugins the launcher needs into `usr/plugins` (platforms `xcb`, `wayland`,
   `offscreen`; `xdg-shell`; `bradient`/`adwaita` decorations; SVG icon engine + image format;
   compose input context) and write `usr/bin/qt.conf` (`Prefix=..`, `Plugins=plugins`).
3. `linuxdeploy` copies every dependency of both executables and of those plugins into `usr/lib`
   and rewrites RPATHs to `$ORIGIN`-relative paths. `--exclude-library 'libvulkan.so*'` keeps the
   host loader; linuxdeploy's own exclude list keeps glibc, libGL/EGL and the X11/Wayland core libs
   on the host. SDL3 loads X11/Wayland/PipeWire/PulseAudio at run time from the host as usual.
4. Third-party licence texts go to `usr/share/licenses/fifa99-native/third-party`.

The AppImage is made by `linuxdeploy --output appimage` (linuxdeploy-plugin-appimage). The portable
archive is the same tree without the AppImage-specific top-level files, plus run scripts.

## Windows (`packaging/windows/build-windows.sh`)

One source tree: the Windows build is the same CMake project cross-compiled with MinGW-w64 (Arch
`mingw-w64-gcc`) against an MSYS2 ucrt64 prefix that `sysroot.sh` unpacks with a rootless pacman
(SDL3, OpenAL Soft, libarchive, libpng, OpenSSL, Qt 6, Vulkan headers/loader import library, NSIS), plus an
FFmpeg built with only the EA MAD decoder and swscale. Platform code sits behind `#ifdef _WIN32` in the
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
packaging/appimage/build-appimage.sh      # -> dist/fifa99-native-<ver>-x86_64.AppImage
packaging/portable/build-portable.sh      # -> dist/fifa99-native-<ver>-x86_64.tar.gz
packaging/release.sh                      # clean build, ctest, both packages, dist/SHA256SUMS
packaging/smoke.sh [dist]                 # smoke test of the packages from an empty HOME (below)
.github/scripts/package.sh                # validation + release.sh + smoke.sh (what CI runs)
```

Variables: `BUILD_DIR` (default `build-release`), `OUT_DIR` (default `dist`), `SKIP_BUILD=1`
(reuse the build), `VERSION` (default: `project(... VERSION)` in `CMakeLists.txt`), `F99_GAME_DIR`
(release.sh: enables the tests that need original files), `LINUXDEPLOY`, `QTPATHS`/`QT_PLUGIN_DIR`.
Tools: cmake, ninja, `linuxdeploy` and `linuxdeploy-plugin-appimage` (in `PATH` or
`~/.local/bin`). Without FUSE, run them with `APPIMAGE_EXTRACT_AND_RUN=1`.

## Release process

1. Bump `project(fifa99native VERSION x.y.z)`, add a `<release>` to the metainfo, the `pkgver` of the
   PKGBUILD and a CHANGELOG.md entry.
2. `.github/scripts/package.sh` locally (validates the desktop entries, metainfo and PKGBUILD, runs
   `packaging/release.sh`, then `packaging/smoke.sh`); with `F99_GAME_DIR` the original-data tests and the
   game-file part of the smoke test run too.
3. Tag `vX.Y.Z` and push. `release.yml` runs the same script in `archlinux:latest` (without game files)
   and attaches the AppImage, the archive and `SHA256SUMS` to the GitHub release. Every CI push also
   uploads them as a workflow artifact (`ci.yml` job `package`).

### Smoke test (`packaging/smoke.sh [DIST]`)

Run from a scratch directory under `/tmp` with `HOME` set to an empty directory and no `XDG_*`
variables, as a new user:

1. `sha256sum -c SHA256SUMS`; unpack the portable archive.
2. Bundled libraries: nothing `not found`; SDL3, OpenAL, libarchive and FFmpeg resolve inside the
   package; no `libvulkan` and no game file in it.
3. `fifa99-launcher --version`, `--self-test` (portable and AppImage), `fifa99 --help`.
4. With `F99_GAME_DIR` (your files): linked as `~/Games/FIFA 99`, the launcher's self-test must
   auto-detect it and `fifa99-launcher --validate` must report it playable; then, through the settings
   file only, the portable `fifa99` renders the front end and a 900-tick match with its audio mixed to
   WAV (original mode), and the AppImage's `fifa99` a match in enhanced 16:9. `SMOKE_KEEP=DIR` keeps the
   renders.

0.3.0 result: see [TESTING.md](TESTING.md#latest-results).

The binaries are built on the CI distribution (Arch), so they need a glibc at least as new as it
(2.44 for 0.2.0 and 0.3.0, set by the bundled FFmpeg). For older distributions build from source or use the PKGBUILD/distribution packages.

### Licences in the packages

`usr/share/licenses/fifa99-native/`: `INSTALL.md`, `LEGAL.md`, and `third-party/` with the bundled
libraries' licence texts and a README listing them with their source locations. The FFmpeg build
bundled from Arch is GPL-3.0-only — see [LEGAL.md](LEGAL.md) before publishing.

## Tests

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
