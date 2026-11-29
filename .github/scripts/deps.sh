#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Arch Linux packages for the CI jobs (archlinux:latest container). Usage: deps.sh [build|lint|package]...
# build: compilers + every library the modules link (FFmpeg for MAD video, Qt 6 for the launcher) and
# lavapipe (vulkan-swrast) so the Vulkan tests run on the GPU-less runner.
set -euo pipefail
build=(base-devel git cmake ninja clang sdl3 vulkan-headers vulkan-icd-loader vulkan-validation-layers vulkan-swrast
       shaderc glslang openal libpng zlib ffmpeg mesa python python-numpy python-pillow glm openssl libarchive
       qt6-base qt6-svg)
lint=(git clang)
# package also cross-builds the Windows zip + setup.exe (MinGW-w64; Wine runs makensis and the Windows tests).
package=("${build[@]}" qt6-wayland wget file desktop-file-utils appstream namcap mingw-w64-gcc wine zip unzip)
pkgs=()
for set in "${@:-build}"; do
    case $set in
        build) pkgs+=("${build[@]}") ;;
        lint) pkgs+=("${lint[@]}") ;;
        package) pkgs+=("${package[@]}") ;;
        *) echo "unknown set $set" >&2; exit 2 ;;
    esac
done
pacman -Syu --noconfirm --needed "${pkgs[@]}"
git config --global --add safe.directory '*' # checkout owned by another uid (actions/checkout, docker mounts)
