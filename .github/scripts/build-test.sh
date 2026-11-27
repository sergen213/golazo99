#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build every module with ASan/UBSan and run the tests that need no game data (tests that need the
# original files, the original executable or unicorn exit 77 and are reported as skipped).
#   build-test.sh gcc|clang     BUILD_DIR (default build-ci-<compiler>)
set -euo pipefail
compiler=${1:-gcc}
BUILD_DIR=${BUILD_DIR:-build-ci-$compiler}
if [ "$compiler" = clang ]; then export CC=clang CXX=clang++; else export CC=gcc CXX=g++; fi
cmake -S . -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DF99_SANITIZE=ON -DF99_GAME_DIR= \
    -DF99_ORIGINALS_DIR=
cmake --build "$BUILD_DIR"
# detect_leaks=0: the Vulkan loader/drivers and Qt keep process-lifetime allocations.
QT_QPA_PLATFORM=offscreen ASAN_OPTIONS=detect_leaks=0 ctest --test-dir "$BUILD_DIR" --output-on-failure \
    -j"$(nproc)" --timeout 1800
