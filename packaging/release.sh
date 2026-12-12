#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Release: clean Release build, full test suite, AppImage + portable archive, the Windows zip + setup.exe
# (packaging/windows/build-windows.sh; SKIP_WINDOWS=1 leaves them out, WINDOWS_TESTS=1 runs the Windows suite under
# Wine), SHA256SUMS.
#   OUT_DIR (default dist), BUILD_DIR (default build-release), F99_GAME_DIR (optional: enables
#   the tests that need original game files), F99_ORIGINALS_DIR and F99_ORACLE_PYTHON (optional: the
#   original-tree and unicorn oracle tests), WINDOWS_BUILD_DIR (default build-win-release),
#   CTEST_PARALLEL_LEVEL (default 2), VERSION (optional override).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export BUILD_DIR="$(realpath -m "${BUILD_DIR:-$ROOT/build-release}")"
export OUT_DIR="$(realpath -m "${OUT_DIR:-$ROOT/dist}")"
. "$ROOT/packaging/linux/deploy.sh"
VER="$(f99_version "$ROOT")"
export CTEST_PARALLEL_LEVEL="${CTEST_PARALLEL_LEVEL:-2}"
[[ $CTEST_PARALLEL_LEVEL =~ ^[1-9][0-9]*$ ]] || { echo 'expected a positive CTEST_PARALLEL_LEVEL' >&2; exit 1; }

rm -rf "$BUILD_DIR"
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DF99_GAME_DIR="${F99_GAME_DIR:-}" -DF99_ORIGINALS_DIR="${F99_ORIGINALS_DIR:-}" \
    ${F99_ORACLE_PYTHON:+-DF99_ORACLE_PYTHON="$F99_ORACLE_PYTHON"}
cmake --build "$BUILD_DIR"
QT_QPA_PLATFORM=offscreen ctest --test-dir "$BUILD_DIR" --output-on-failure

SKIP_BUILD=1 "$ROOT/packaging/appimage/build-appimage.sh"
SKIP_BUILD=1 "$ROOT/packaging/portable/build-portable.sh"
ASSETS=("golazo99-$VER-x86_64.AppImage" "golazo99-$VER-x86_64.tar.gz")
if [ "${SKIP_WINDOWS:-0}" != 1 ]; then
  BUILD_DIR="${WINDOWS_BUILD_DIR:-$ROOT/build-win-release}" TESTS="${WINDOWS_TESTS:-0}" VERSION="$VER" "$ROOT/packaging/windows/build-windows.sh"
  ASSETS+=("golazo99-$VER-windows-x64.zip" "golazo99-$VER-windows-x64-setup.exe")
fi
cd "$OUT_DIR"
sha256sum "${ASSETS[@]}" > SHA256SUMS
cat SHA256SUMS
