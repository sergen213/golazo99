#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Windows x64 release from Linux: MinGW-w64 cross build against the MSYS2 ucrt64 prefix (sysroot.sh), then
#   dist/golazo99-<version>-windows-x64.zip        portable tree, also what the installed launcher updates from
#   dist/golazo99-<version>-windows-x64-setup.exe  NSIS wrapper around golazo99-setup (golazo99-setup.nsi)
# The zip holds golazo99-<version>-windows-x64/usr/{bin,share}: the same layout as the Linux archive, so the
# launcher's install and update code is shared. Every DLL an executable imports is bundled from the prefix; anything
# not found there must be a Windows or GPU-driver DLL (vulkan-1.dll) and is listed in system_dll.
#   F99_W64_SYSROOT (default build-win-deps), BUILD_DIR (default build-win-release), OUT_DIR (default dist),
#   SKIP_BUILD=1 (reuse BUILD_DIR), TESTS=1 (run ctest under Wine), F99_GAME_DIR (tests with game data).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SYSROOT="$(realpath -m "${F99_W64_SYSROOT:-$ROOT/build-win-deps}")"
W64="$SYSROOT/ucrt64"
BUILD_DIR="$(realpath -m "${BUILD_DIR:-$ROOT/build-win-release}")"
OUT_DIR="$(realpath -m "${OUT_DIR:-$ROOT/dist}")"
VER="${VERSION:-$(sed -n 's/^project(fifa99native VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")}"
NAME="golazo99-$VER-windows-x64"
STAGE="$BUILD_DIR/stage/$NAME"
export F99_W64_ROOT="$W64"
compgen -G "$SYSROOT/ffmpeg-*.done" >/dev/null || "$ROOT/packaging/windows/sysroot.sh" # its last step

if [ "${SKIP_BUILD:-0}" != 1 ]; then
  rm -rf "$BUILD_DIR"
  cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ROOT/packaging/windows/mingw-w64.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DF99_GAME_DIR="${F99_GAME_DIR:-}"
  cmake --build "$BUILD_DIR"
fi
if [ "${TESTS:-0}" = 1 ]; then
  # Own Wine prefix without winebus (the host's gamepads would show up as extra devices); the test executables find
  # the prefix's DLLs and Qt plugins through WINEPATH. Wine's Vulkan has no layers: no validation (tests/CMakeLists.txt).
  export WINEPREFIX="$BUILD_DIR/wine/test" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d;winebus.sys=d'
  mkdir -p "$WINEPREFIX"; wineserver -k 2>/dev/null || true; wineboot -i >/dev/null 2>&1
  WINEPATH="$(winepath -w "$W64/bin")" QT_QPA_PLATFORM=offscreen \
    ctest --test-dir "$BUILD_DIR" --output-on-failure -j"$(nproc)" --timeout 900
  wineserver -k 2>/dev/null || true; unset WINEPREFIX
fi

rm -rf "$BUILD_DIR/stage" && mkdir -p "$STAGE"
DESTDIR="$STAGE" cmake --install "$BUILD_DIR" --strip
BIN="$STAGE/usr/bin"

# Qt: the Windows platform plugin, the native style, TLS (Schannel: no OpenSSL needed for HTTPS updates).
for p in platforms/qwindows.dll styles/qmodernwindowsstyle.dll tls/qschannelbackend.dll tls/qcertonlybackend.dll; do
  [ -f "$W64/share/qt6/plugins/$p" ] || { echo "missing Qt plugin $p" >&2; exit 1; }
  mkdir -p "$BIN/$(dirname "$p")" && cp "$W64/share/qt6/plugins/$p" "$BIN/$p"
done
printf '[Paths]\nPrefix = .\nPlugins = .\n' > "$BIN/qt.conf"

system_dll() {
  local d=${1,,}
  [[ $d =~ ^(api-ms-win-|ext-ms-win-) ]] && return 0
  [[ $d =~ ^(kernel32|user32|gdi32|gdiplus|advapi32|shell32|shlwapi|ole32|oleaut32|comdlg32|comctl32|uxtheme|dwmapi|imm32|winmm|version|setupapi|cfgmgr32|hid|ws2_32|wsock32|mswsock|iphlpapi|dnsapi|bcrypt|bcryptprimitives|ncrypt|crypt32|secur32|wintrust|userenv|netapi32|authz|mpr|wtsapi32|rpcrt4|psapi|dbghelp|shcore|propsys|d3d9|d3d11|d3d12|dxgi|dcomp|d2d1|dwrite|dsound|xinput1_4|xinput9_1_0|msvcrt|ucrtbase|ntdll|powrprof|usp10|winspool\.drv|opengl32|glu32|vulkan-1|avrt|mfplat|mf|mfreadwrite|mfuuid|ksuser|normaliz|wldap32|winhttp|wininet|urlmon|msimg32|oleacc|windowscodecs|mscms|cryptnet|dxcore|xmllite|evr|strmiids|ole32)\.dll$ ]]
}
pending=("$BIN"/*.exe "$BIN"/*/*.dll); declare -A seen
while ((${#pending[@]})); do
  pe=${pending[-1]}; unset 'pending[-1]'
  for dll in $(x86_64-w64-mingw32-objdump -p "$pe" | sed -n 's/.*DLL Name: //p'); do
    key=${dll,,}; [[ -n ${seen[$key]:-} ]] && continue; seen[$key]=1
    system_dll "$dll" && continue
    if [[ -f $W64/bin/$dll ]]; then x86_64-w64-mingw32-strip -o "$BIN/$dll" "$W64/bin/$dll"; pending+=("$BIN/$dll")
    else echo "unresolved DLL: $dll (from $pe)" >&2; exit 1; fi
  done
done

# Licences: ours and the statically linked ones (cmake --install), and each bundled MSYS2 package's.
LIC="$STAGE/usr/share/licenses"
for dll in "$BIN"/*.dll "$BIN"/*/*.dll; do
  grep -l "^ucrt64/\(bin\|share/qt6/plugins\)/.*$(basename "$dll")\$" "$SYSROOT"/var/lib/pacman/local/*/files 2>/dev/null |
    xargs -r -n1 dirname | xargs -r -n1 basename || true
done | sort -u > "$LIC/bundled-msys2-packages.txt"
while read -r p; do
  n=${p%-*-*}; n=${n#mingw-w64-ucrt-x86_64-}
  find "$W64/share/licenses" -mindepth 1 -maxdepth 1 -iname "$n" -exec cp -r {} "$LIC/" \;
done < "$LIC/bundled-msys2-packages.txt"
cp "$ROOT/docs/INSTALL.md" "$STAGE/INSTALL.md"
cp "$ROOT/packaging/windows/README-windows.txt" "$STAGE/README.txt"

mkdir -p "$OUT_DIR"
rm -f "$OUT_DIR/$NAME.zip" "$OUT_DIR/$NAME-setup.exe"
(cd "$BUILD_DIR/stage" && zip -qr9 "$OUT_DIR/$NAME.zip" "$NAME")
# Original data by extension (any case); the original's FIFA99.EXE is upper case (ours: usr/bin/fifa99.exe).
if unzip -Z1 "$OUT_DIR/$NAME.zip" | grep -v '/share/fifa99-native/models/' | grep -iE '\.(big|fsh|bnk|asf|mad|viv)$|/data/' ||
   unzip -Z1 "$OUT_DIR/$NAME.zip" | grep -E '/FIFA99\.EXE$'; then
  echo "original game file in the zip" >&2; exit 1
fi

# Installer: makensis.exe from the prefix under Wine (paths as Z:\...).
winpath() { echo "Z:$(realpath "$1" | tr / '\\')"; }
mkdir -p "$BUILD_DIR/wine"
WINEPREFIX="${NSIS_WINEPREFIX:-$BUILD_DIR/wine/prefix}" WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' \
  wine "$W64/bin/makensis.exe" -V2 -INPUTCHARSET UTF8 "-DVERSION=$VER" "-DSTAGE=$(winpath "$STAGE")" \
  "-DOUTFILE=$(winpath "$OUT_DIR")\\$NAME-setup.exe" "$(winpath "$ROOT/packaging/windows/golazo99-setup.nsi")"
[ -s "$OUT_DIR/$NAME-setup.exe" ] || { echo "installer not built" >&2; exit 1; }
ls -l "$OUT_DIR/$NAME.zip" "$OUT_DIR/$NAME-setup.exe"
