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

## Commands

```sh
packaging/appimage/build-appimage.sh      # -> dist/fifa99-native-<ver>-x86_64.AppImage
packaging/portable/build-portable.sh      # -> dist/fifa99-native-<ver>-x86_64.tar.gz
packaging/release.sh                      # clean build, ctest, both packages, dist/SHA256SUMS
```

Variables: `BUILD_DIR` (default `build-release`), `OUT_DIR` (default `dist`), `SKIP_BUILD=1`
(reuse the build), `VERSION` (default: `project(... VERSION)` in `CMakeLists.txt`), `F99_GAME_DIR`
(release.sh: enables the tests that need original files), `LINUXDEPLOY`, `QTPATHS`/`QT_PLUGIN_DIR`.
Tools: cmake, ninja, `linuxdeploy` and `linuxdeploy-plugin-appimage` (in `PATH` or
`~/.local/bin`). Without FUSE, run them with `APPIMAGE_EXTRACT_AND_RUN=1`.

## Release process

1. Bump `project(fifa99native VERSION x.y.z)` and add a `<release>` to the metainfo.
2. `packaging/release.sh` locally (optionally with `F99_GAME_DIR` for the original-data tests).
3. Smoke outside the build tree (see below), then tag `vX.Y.Z` and push. `release.yml` repeats the
   build/test/package in `archlinux:latest`, runs both packages' `--self-test`, and attaches the
   AppImage, the archive and `SHA256SUMS` to the GitHub release.

Smoke check (what was run for 0.1.0):

```sh
tar -C /tmp/smoke -xzf dist/fifa99-native-<ver>-x86_64.tar.gz
cd /tmp/smoke/fifa99-native-<ver>-x86_64
QT_QPA_PLATFORM=offscreen ./fifa99-launcher --self-test
ldd usr/bin/fifa99 usr/bin/fifa99-launcher | grep -E 'not found|build-|libvulkan'   # only the host libvulkan
./fifa99 --screenshot /tmp/ui.png --scene ui --game-dir <game> --width 1280 --height 960
dist/fifa99-native-<ver>-x86_64.AppImage --appimage-extract-and-run --self-test
dist/fifa99-native-<ver>-x86_64.AppImage --appimage-extract-and-run fifa99 --screenshot /tmp/ui2.png --scene ui
```

The binaries are built on the CI distribution (Arch), so they need a glibc at least as new as it.
For older distributions build from source or use the PKGBUILD/distribution packages.

## Tests

`tests/launcher.cmake`: `test_config` (settings model), `test_launcher_ui` (drives every page
offscreen: add + extract a synthetic ISO, validate, rebind keys with live key events, import/back up
saves, save settings; `F99_UI_SHOTS=<dir>` writes page screenshots), `test_launcher_selftest`
(`fifa99-launcher --self-test` with isolated XDG directories).
