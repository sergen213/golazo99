#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds dist/golazo99-<version>-x86_64.tar.gz: a relocatable tree (usr/bin, usr/lib with
# $ORIGIN-relative RPATHs, usr/plugins) plus ./fifa99-launcher and ./fifa99 run scripts.
#   BUILD_DIR, OUT_DIR, SKIP_BUILD, VERSION as for appimage/build-appimage.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/packaging/linux/deploy.sh"
BUILD_DIR="$(realpath -m "${BUILD_DIR:-$ROOT/build-release}")"
OUT_DIR="$(realpath -m "${OUT_DIR:-$ROOT/dist}")"
VER="$(f99_version "$ROOT")"
NAME="golazo99-$VER-x86_64"
STAGE="$BUILD_DIR/portable/$NAME"
export PATH="$PATH:$HOME/.local/bin"

[ "${SKIP_BUILD:-0}" = 1 ] || f99_build "$ROOT" "$BUILD_DIR"
f99_deploy "$BUILD_DIR" "$STAGE"
rm -f "$STAGE/AppRun" "$STAGE/.DirIcon" "$STAGE"/*.desktop "$STAGE"/*.png "$STAGE"/*.svg
install -m 755 "$ROOT/packaging/portable/run.sh" "$STAGE/fifa99-launcher"
ln -sf fifa99-launcher "$STAGE/fifa99"
cp "$ROOT/docs/INSTALL.md" "$STAGE/INSTALL.md"
python3 "$ROOT/packaging/check-payload.py" "$STAGE" linux --bundled

mkdir -p "$OUT_DIR"
OUT="$OUT_DIR/$NAME.tar.gz"
tar -C "$BUILD_DIR/portable" --owner=0 --group=0 --numeric-owner -czf "$OUT" "$NAME"
echo "$OUT"
