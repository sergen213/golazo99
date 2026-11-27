#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Release: clean Release build, full test suite, AppImage + portable archive, SHA256SUMS.
#   OUT_DIR (default dist), BUILD_DIR (default build-release), F99_GAME_DIR (optional: enables
#   the tests that need original game files), F99_ORIGINALS_DIR and F99_ORACLE_PYTHON (optional: the
#   original-tree and unicorn oracle tests), VERSION (optional override).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export BUILD_DIR="$(realpath -m "${BUILD_DIR:-$ROOT/build-release}")"
export OUT_DIR="$(realpath -m "${OUT_DIR:-$ROOT/dist}")"
. "$ROOT/packaging/linux/deploy.sh"
VER="$(f99_version "$ROOT")"

rm -rf "$BUILD_DIR"
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DF99_GAME_DIR="${F99_GAME_DIR:-}" -DF99_ORIGINALS_DIR="${F99_ORIGINALS_DIR:-}" \
    ${F99_ORACLE_PYTHON:+-DF99_ORACLE_PYTHON="$F99_ORACLE_PYTHON"}
cmake --build "$BUILD_DIR"
QT_QPA_PLATFORM=offscreen ctest --test-dir "$BUILD_DIR" --output-on-failure -j"$(nproc)"

SKIP_BUILD=1 "$ROOT/packaging/appimage/build-appimage.sh"
SKIP_BUILD=1 "$ROOT/packaging/portable/build-portable.sh"
cd "$OUT_DIR"
sha256sum "fifa99-native-$VER-x86_64.AppImage" "fifa99-native-$VER-x86_64.tar.gz" > SHA256SUMS
cat SHA256SUMS
