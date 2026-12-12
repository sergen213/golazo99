#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Exercise both install branches without touching the developer's checkout or using any game files.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/golazo-package.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
cat > CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.28)
project(package_test LANGUAGES NONE)
set(CMAKE_INSTALL_LIBDIR lib)
set(WIN32 ${WINDOWS_LAYOUT})
add_subdirectory(packaging)
EOF
ln -s "$root"/{docs,third_party} .
cp "$root/LICENSE" .
mkdir -p assets/models/local/nested packaging
ln -s "$root"/packaging/{CMakeLists.txt,linux,notices,windows} packaging/
cp "$root"/packaging/{assets,menus}.sha256 packaging/
while read -r hash path; do
    [[ $path != packaging/windows/* ]] || continue
    mkdir -p "$(dirname "$path")"
    cp "$root/$path" "$path"
done < packaging/assets.sha256
printf 'private\n' > assets/lighting/local.ini
printf 'private\n' > packaging/icons/hicolor/128x128/apps/private.png
printf 'private\n' > assets/models/local/model.ini
printf 'private\n' > assets/models/local/nested/face.FSH
read -r _ layer < packaging/menus.sha256
mkdir -p "assets/$(dirname "$layer")"
printf 'private\n' > "assets/$layer"
archive=${1:-}
for platform in linux windows; do
    windows=OFF; if [[ $platform == windows ]]; then windows=ON; fi
    cmake -S . -B "build-$platform" -DWINDOWS_LAYOUT="$windows" -DCMAKE_INSTALL_PREFIX=/usr \
        ${archive:+"-DF99_MENU_ARCHIVE=$archive"}
    archive="$tmp/build-$platform/packaging/menus-4k.zip"
    DESTDIR="$tmp/$platform" cmake --install "build-$platform"
    guard=(python3 "$root/packaging/check-payload.py" "$platform" "$platform")
    "${guard[@]}"
    data="$platform/usr/share/fifa99-native"
    (cd "$data" && sha256sum --check --quiet "$tmp/packaging/menus.sha256")
    mv "$data/$layer" original.png
    if "${guard[@]}"; then echo "accepted missing $layer" >&2; exit 1; fi
    printf 'changed\n' > "$data/$layer"
    if "${guard[@]}"; then echo "accepted changed $layer" >&2; exit 1; fi
    mv original.png "$data/$layer"
    cmp assets/lighting/clear_day.ini "$platform/usr/share/fifa99-native/lighting/clear_day.ini"
    [[ ! -e $platform/usr/share/fifa99-native/models && ! -e $platform/usr/share/fifa99-native/lighting/local.ini ]]
    [[ ! -e $platform/usr/share/icons/hicolor/128x128/apps/private.png ]]
    for path in usr/share/fifa99-native/ui/MATCHSEL/private.png \
        usr/share/fifa99-native/models/private/model.ini usr/share/fifa99-native/lighting/private.ini \
        usr/lib/nested/file.BiG usr/share/texture.fsh usr/bin/db.DbI usr/plugins/FIFA99.ICO usr/lib/file.rAv \
        usr/bin/FIFA99.EXE usr/bin/vulkan-1.dll usr/lib/libvulkan.so.1; do
        mkdir -p "$platform/$(dirname "$path")"
        touch "$platform/$path"
        if "${guard[@]}"; then echo "accepted $path" >&2; exit 1; fi
        rm "$platform/$path"
    done
    # A library must have a matching notice and inventory digest, not just an allowed suffix.
    lib=usr/lib/libtest.so.1
    if [[ $platform == windows ]]; then lib=usr/bin/test.dll; fi
    notices="$platform/usr/share/licenses/fifa99-native/third-party"
    mkdir -p "$notices/test"
    printf 'notice\n' > "$notices/test/LICENSE"
    printf 'library\n' > "$platform/$lib"
    hash=$(sha256sum "$platform/$lib")
    printf '{"test":{"files":{"%s":"%s"}}}\n' "$lib" "${hash%% *}" > "$notices/libraries.json"
    "${guard[@]}" --bundled
    printf 'changed\n' >> "$platform/$lib"
    if "${guard[@]}" --bundled; then echo "accepted changed library $lib" >&2; exit 1; fi
done
[[ $(<"assets/$layer") == private ]]
[[ $(<assets/models/local/model.ini) == private && $(<assets/lighting/local.ini) == private ]]
printf 'private\n' > assets/lighting/clear_day.ini
if DESTDIR="$tmp/changed" cmake --install build-linux; then echo 'accepted a changed default' >&2; exit 1; fi
