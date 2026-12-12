#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Smoke test of the release packages outside the source/build tree, with an empty HOME and no XDG
# overrides, as a new user would run them.
#   smoke.sh [DIST_DIR]   (default dist; needs SHA256SUMS, the AppImage and the tar.gz)
# With F99_GAME_DIR (your own game files): the launcher must auto-detect them (linked as ~/Games/FIFA 99),
# validate them as playable, and both packages render the front end and a match offscreen.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="$(realpath "${1:-dist}")"
export APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=offscreen
cd "$DIST"
# Accept exactly one Linux pair and optionally the Windows pair for the same version.
version=$(sed -nE 's/^[0-9a-f]{64}  golazo99-([0-9]+\.[0-9]+\.[0-9]+)-x86_64\.AppImage$/\1/p' SHA256SUMS)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'invalid release version in SHA256SUMS' >&2; exit 1; }
name="golazo99-$version-x86_64"
win="golazo99-$version-windows-x64"
assets=("$name.AppImage" "$name.tar.gz")
if grep -q -- '-windows-' SHA256SUMS; then assets+=("$win.zip" "$win-setup.exe"); fi
diff -u <(printf '%s\n' "${assets[@]}" | sort) <(cut -c67- SHA256SUMS | sort)
sha256sum --strict -c SHA256SUMS
appimage="$DIST/$name.AppImage"
tarball="$DIST/$name.tar.gz"

T="$(mktemp -d "${TMPDIR:-/tmp}/f99-smoke.XXXXXX")"
trap 'rm -rf "$T"' EXIT
export HOME="$T/home"
GAME="${F99_GAME_DIR:-}" # used only through the launcher/settings below, as a user would
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_STATE_HOME XDG_CACHE_HOME F99_CONFIG F99_GAME_DIR F99_INSTALL_ROOT
mkdir -p "$HOME" "$T/portable"
cd "$T"
tar -C "$T/portable" -xzf "$tarball"
P="$T/portable/$name"
python3 "$ROOT/packaging/check-payload.py" "$P" linux --bundled
env -u APPIMAGE_EXTRACT_AND_RUN "$appimage" --appimage-extract >/dev/null
python3 "$ROOT/packaging/check-payload.py" "$T/squashfs-root" linux --bundled
if (( ${#assets[@]} == 4 )); then
    bsdtar -xf "$DIST/$win.zip"
    python3 "$ROOT/packaging/check-payload.py" "$T/$win" windows --bundled
fi

echo "== bundled libraries"
for tree in "$P" "$T/squashfs-root"; do
    ldd "$tree"/usr/bin/{fifa99,fifa99-launcher,golazo99-setup} "$tree"/usr/plugins/*/*.so > "$T/dependencies"
    if grep 'not found' "$T/dependencies"; then exit 1; fi
    for lib in libSDL3 libopenal libarchive libavcodec libQt6Widgets; do
        grep "$lib[^ ]* => " "$T/dependencies" | grep -F "=> $tree/" >/dev/null || { echo "$lib not bundled" >&2; exit 1; }
    done
done

echo "== launcher"
"$P/fifa99-launcher" --version
"$P/fifa99-launcher" --self-test
"$appimage" --launcher --self-test >/dev/null
"$P/fifa99" --help >/dev/null

echo "== setup: install from the AppImage, run the installed launcher, uninstall"
"$appimage" --version | grep -F "golazo99-setup"
mkdir -p "$T/media/DATA/BE" # a DATA tree is enough to install; validation is the launcher's job
"$appimage" --install "$T/media" --no-desktop-shortcut
R="$HOME/.local/share/golazo99"
"$R/current/usr/bin/fifa99-launcher" --self-test >/dev/null
grep -F "data = $T/media" "$HOME/.config/fifa99-native/settings.ini"
grep -F "$R/current/usr/bin/fifa99-launcher" "$HOME/.local/share/applications/golazo99.desktop"
"$R/current/usr/bin/golazo99-setup" --uninstall
[[ ! -e $R && ! -e $HOME/.local/share/applications/golazo99.desktop && -d $T/media/DATA/BE ]]
rm -rf "$HOME/.config/fifa99-native" # back to a new user for the checks below

if [ -n "$GAME" ]; then
    echo "== user-supplied game files: discovery, validation"
    mkdir -p "$HOME/Games"
    ln -s "$GAME" "$HOME/Games/FIFA 99"
    "$P/fifa99-launcher" --self-test | grep -F "$HOME/Games/FIFA 99"
    "$P/fifa99-launcher" --validate # no settings yet: validates the auto-detected folder
    mkdir -p "$HOME/.config/fifa99-native"
    printf '[meta]\nversion = 1\n[game]\ndata = %s\n' "$HOME/Games/FIFA 99" > "$HOME/.config/fifa99-native/settings.ini"

    echo "== game: front end and a match, offscreen"
    "$P/fifa99" --screenshot "$T/fe.png" --fe-script wait:30 --width 640 --height 480
    "$P/fifa99" --scene match --screenshot "$T/match" --match-ticks 900 --match-shots 900 --match-audio "$T/match.wav" \
        --width 1280 --height 960
    "$appimage" fifa99 --scene match --screenshot "$T/match-appimage" --match-ticks 300 --match-shots 300 --no-audio \
        --mode enhanced --aspect wide --width 1280 --height 720
    for f in fe.png match_t000900.png match-appimage_t000300.png match.wav; do
        [ -s "$T/$f" ] || { echo "missing $f" >&2; exit 1; }
        file "$T/$f"
    done
    if [ -n "${SMOKE_KEEP:-}" ]; then mkdir -p "$SMOKE_KEEP" && cp "$T"/*.png "$T"/*.wav "$SMOKE_KEEP"/; fi
fi
echo "smoke test passed"
