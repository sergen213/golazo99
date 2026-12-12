#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds dist/golazo99-<version>-x86_64.AppImage (launcher + game, bundled SDL3/OpenAL/
# libarchive/Qt 6; the host Vulkan loader and drivers are used).
#   BUILD_DIR   build directory (default build-release)    OUT_DIR  output (default dist)
#   SKIP_BUILD=1  reuse an existing BUILD_DIR               VERSION  override the CMake version
# Needs: cmake, ninja, linuxdeploy + linuxdeploy-plugin-appimage (PATH or ~/.local/bin).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/packaging/linux/deploy.sh"
BUILD_DIR="$(realpath -m "${BUILD_DIR:-$ROOT/build-release}")"
OUT_DIR="$(realpath -m "${OUT_DIR:-$ROOT/dist}")"
VER="$(f99_version "$ROOT")"
APPDIR="$BUILD_DIR/AppDir"
export PATH="$PATH:$HOME/.local/bin"

[ "${SKIP_BUILD:-0}" = 1 ] || f99_build "$ROOT" "$BUILD_DIR"
f99_deploy "$BUILD_DIR" "$APPDIR" --custom-apprun "$ROOT/packaging/appimage/AppRun"
python3 "$ROOT/packaging/check-payload.py" "$APPDIR" linux --bundled

mkdir -p "$OUT_DIR"
OUT="$OUT_DIR/golazo99-$VER-x86_64.AppImage"
rm -f "$OUT"
# The output plugin alone: `linuxdeploy --output appimage` would redeploy without the excludes.
PLUGIN="$(command -v linuxdeploy-plugin-appimage || command -v linuxdeploy-plugin-appimage-x86_64.AppImage)"
(cd "$OUT_DIR" && ARCH=x86_64 LDAI_OUTPUT="$OUT" "$PLUGIN" --appdir "$APPDIR")
chmod +x "$OUT"
echo "$OUT"
