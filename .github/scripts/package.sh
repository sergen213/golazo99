#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Packaging validation + release artifacts: desktop entries, AppStream metainfo, PKGBUILD, then
# packaging/release.sh (clean Release build, tests, AppImage, portable tar.gz, SHA256SUMS) and a smoke
# test of both packages from a scratch directory with an empty HOME.
#   OUT_DIR (default dist), BUILD_DIR (default build-release), VERSION, F99_GAME_DIR (optional: the
#   smoke test then also validates the game files and renders a match screenshot offscreen).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
export OUT_DIR="$(realpath -m "${OUT_DIR:-dist}")" APPIMAGE_EXTRACT_AND_RUN=1
export PATH="$PATH:$HOME/.local/bin"

desktop-file-validate packaging/linux/*.desktop
# Errors fail; warnings are listed (url-homepage-missing: the project has no public homepage yet).
appstreamcli validate --no-net --no-color packaging/linux/*.metainfo.xml | tee /tmp/appstream.log || true
if grep -E '^E: ' /tmp/appstream.log; then exit 1; fi
(cd packaging/arch && makepkg --printsrcinfo >/dev/null) # PKGBUILD parses
namcap packaging/arch/PKGBUILD | { grep -E ' E: ' && exit 1 || true; }

if ! command -v linuxdeploy >/dev/null && [ ! -x "$HOME/.local/bin/linuxdeploy" ]; then
    mkdir -p "$HOME/.local/bin"
    base=https://github.com/linuxdeploy
    wget -q -O "$HOME/.local/bin/linuxdeploy" "$base/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
    wget -q -O "$HOME/.local/bin/linuxdeploy-plugin-appimage" \
        "$base/linuxdeploy-plugin-appimage/releases/download/continuous/linuxdeploy-plugin-appimage-x86_64.AppImage"
    chmod +x "$HOME/.local/bin/"linuxdeploy*
fi
# The Windows zip + setup.exe need the MinGW-w64 cross compiler and Wine (deps.sh package set); a CI image built
# before they were added says so and leaves them out.
if ! command -v x86_64-w64-mingw32-g++ >/dev/null || ! command -v wine >/dev/null; then
    echo "::warning::no MinGW-w64/Wine in this image (rebuild .github/ci-image): Windows packages skipped"
    export SKIP_WINDOWS=1
fi
[ "${SKIP_RELEASE:-0}" = 1 ] || packaging/release.sh
"$ROOT/packaging/smoke.sh" "$OUT_DIR"
# Both workflows upload globs. A reused dist/ must not publish unreviewed older artifacts.
cd "$OUT_DIR"
shopt -s nullglob
diff -u <(cut -c67- SHA256SUMS | sort) <(printf '%s\n' *.AppImage *.tar.gz *-windows-x64.zip *-windows-x64-setup.exe | sort)
