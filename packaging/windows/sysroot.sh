#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Bootstraps the MSYS2 ucrt64 prefix the Windows cross build links against (rootless pacman, no MSYS2 install), plus
# a minimal FFmpeg (only the EA MAD decoder and libswscale, formats/deps/audio.cmake) built into it: MSYS2's full
# FFmpeg would bring some 150 DLLs.
#   F99_W64_SYSROOT (default build-win-deps): output; the prefix is $F99_W64_SYSROOT/ucrt64.
#   FFMPEG_VERSION (default 9.1)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
S="$(realpath -m "${F99_W64_SYSROOT:-$ROOT/build-win-deps}")"
mkdir -p "$S/cache" "$S/var/lib/pacman"
cat > "$S/pacman.conf" <<CONF
[options]
Architecture = any
SigLevel = Never
CacheDir = $S/cache
DBPath = $S/var/lib/pacman
[ucrt64]
Server = https://repo.msys2.org/mingw/ucrt64
Server = https://mirror.umd.edu/msys2/mingw/ucrt64
Server = https://mirror.msys2.org/mingw/ucrt64
CONF
P=mingw-w64-ucrt-x86_64
PKGS=($P-sdl3 $P-openal $P-openssl $P-libarchive $P-libpng $P-zlib $P-glm $P-vulkan-headers $P-vulkan-loader
      $P-qt6-base $P-nsis)
ok=0
for i in 1 2 3 4 5; do  # mirrors stall now and then
  unshare -r pacman --config "$S/pacman.conf" --root "$S" -Sy --needed --noconfirm --noscriptlet "${PKGS[@]}" && { ok=1; break; }
  sleep 5
done
[ $ok = 1 ] || exit 1

FV="${FFMPEG_VERSION:-9.1}"
if [ ! -f "$S/ffmpeg-$FV.done" ]; then
  [ -f "$S/cache/ffmpeg-$FV.tar.xz" ] || curl -fL -o "$S/cache/ffmpeg-$FV.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$FV.tar.xz"
  rm -rf "$S/ffmpeg-src" && mkdir -p "$S/ffmpeg-src" && tar -C "$S/ffmpeg-src" --strip-components=1 -xf "$S/cache/ffmpeg-$FV.tar.xz"
  # --prefix /ucrt64 + DESTDIR, as MSYS2 packages: the toolchain's PKG_CONFIG_SYSROOT_DIR prepends $S to .pc paths.
  (cd "$S/ffmpeg-src" && ./configure --prefix=/ucrt64 --target-os=mingw32 --arch=x86_64 --cross-prefix=x86_64-w64-mingw32- \
     --enable-shared --disable-static --disable-everything --disable-programs --disable-doc --disable-x86asm \
     --disable-avdevice --disable-avformat --disable-avfilter --disable-swresample --disable-network --disable-autodetect \
     --enable-avcodec --enable-swscale --enable-decoder=eamad --extra-ldflags="-static-libgcc" &&
   make -j"$(nproc)" && make install DESTDIR="$S")
  touch "$S/ffmpeg-$FV.done"
fi
