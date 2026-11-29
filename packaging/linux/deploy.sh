# SPDX-License-Identifier: GPL-3.0-or-later
# Sourced by appimage/build-appimage.sh and portable/build-portable.sh.
# f99_deploy <build-dir> <appdir>: installs the CMake build into <appdir>/usr and bundles every
# shared-library dependency (SDL3, OpenAL, libarchive, Qt 6 + its platform plugins) with linuxdeploy,
# which also rewrites RPATHs to $ORIGIN-relative paths. The Vulkan loader, GPU drivers, glibc and
# the libraries on linuxdeploy's exclude list (libGL/EGL, X11/Wayland core, ...) stay on the host.

# Prefer the AppImage builds of linuxdeploy: they bundle patchelf and strip.
f99_find_linuxdeploy() {
    local c
    for c in linuxdeploy-x86_64.AppImage linuxdeploy.appimage linuxdeploy; do
        command -v "$c" && return
        [ -x "$HOME/.local/bin/$c" ] && { echo "$HOME/.local/bin/$c"; return; }
    done
}
: "${LINUXDEPLOY:=$(f99_find_linuxdeploy)}"
: "${QTPATHS:=$(command -v qtpaths6 || { [ -x /usr/lib/qt6/bin/qtpaths6 ] && echo /usr/lib/qt6/bin/qtpaths6; } || echo /usr/lib/x86_64-linux-gnu/qt6/bin/qtpaths6)}" # not Qt 5's qtpaths

f99_version() { # project(... VERSION x.y.z) from the top-level CMakeLists.txt, unless $VERSION is set
    if [ -n "${VERSION:-}" ]; then echo "$VERSION"; return; fi
    sed -nE 's/^project\([^)]*VERSION ([0-9][0-9.]*).*/\1/p' "$1/CMakeLists.txt" | head -n1
}

f99_build() { # f99_build <source> <build-dir>: Release build of the shipped targets
    cmake -S "$1" -B "$2" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
    cmake --build "$2" --target fifa99 fifa99-launcher golazo99-setup
}

f99_licenses() { # third-party licence texts of the bundled libraries
    local dest=$1/usr/share/licenses/fifa99-native/third-party pkg
    mkdir -p "$dest"
    for pkg in sdl3 libsdl3-0 openal libopenal1 libarchive libarchive13 qt6-base libqt6core6 zstd openssl; do
        if [ -d "/usr/share/licenses/$pkg" ]; then
            cp -r "/usr/share/licenses/$pkg" "$dest/"
        elif [ -f "/usr/share/doc/$pkg/copyright" ]; then
            mkdir -p "$dest/$pkg" && cp "/usr/share/doc/$pkg/copyright" "$dest/$pkg/"
        fi
    done
    # FFmpeg as built by the distribution (Arch: GPL-3.0-only build); the licence text comes from SPDX.
    if ls "$1"/usr/lib/libavcodec.so* >/dev/null 2>&1; then
        mkdir -p "$dest/ffmpeg"
        for f in /usr/share/licenses/spdx/GPL-3.0-only.txt /usr/share/licenses/spdx/LGPL-2.1-or-later.txt; do
            [ -f "$f" ] && cp "$f" "$dest/ffmpeg/"
        done
    fi
    cat > "$dest/README.txt" <<'EOF'
FIFA 99 Native (fifa99, fifa99-launcher) is licensed under GPL-3.0-or-later: ../LICENSE.
Bundled libraries and their licences (all compatible with it):
  SDL3 (zlib), OpenAL Soft (LGPL-2.1-or-later), libarchive (BSD-2-Clause), OpenSSL libcrypto
  (Apache-2.0), Qt 6 (LGPL-3.0-only; dynamically linked, replaceable in usr/lib), FFmpeg libavcodec/
  libavutil/libswscale (LGPL-2.1-or-later; the distribution build bundled here is configured with
  --enable-gpl and is therefore GPL-3.0-only), and their dependencies as copied by linuxdeploy.
  Source code: https://www.libsdl.org, https://openal-soft.org, https://libarchive.org,
  https://www.openssl.org, https://download.qt.io/official_releases/qt/, https://ffmpeg.org/download.html
  (and the distribution's source packages for the exact builds).
Statically linked into fifa99: AMD FidelityFX SDK 1.1.4 / FSR 3.1.4 (MIT; share/licenses/fifa99-native/FidelityFX-SDK/LICENSE.txt).
No FIFA 99 game data, executable, logo or other Electronic Arts material is included.
EOF
}

f99_deploy() {
    local build=$1 appdir=$2 qtplugins plugin args=()
    rm -rf "$appdir"
    DESTDIR="$appdir" cmake --install "$build" --prefix /usr

    # Qt plugins the launcher needs: X11/Wayland/offscreen platforms, Wayland shell + decorations,
    # SVG icons, compose input, OpenSSL TLS for the update check (not the adwaita decorations: they pull in
    # GTK/cairo). qt.conf points Qt at usr/plugins relative to usr/bin.
    qtplugins=${QT_PLUGIN_DIR:-$("$QTPATHS" --query QT_INSTALL_PLUGINS)}
    for plugin in platforms/libqxcb.so platforms/libqwayland.so platforms/libqoffscreen.so \
        wayland-shell-integration/libxdg-shell.so wayland-decoration-client/libbradient.so \
        iconengines/libqsvgicon.so imageformats/libqsvg.so \
        platforminputcontexts/libcomposeplatforminputcontextplugin.so tls/libqopensslbackend.so; do
        [ -f "$qtplugins/$plugin" ] || continue
        mkdir -p "$appdir/usr/plugins/$(dirname "$plugin")"
        cp "$qtplugins/$plugin" "$appdir/usr/plugins/$plugin"
        args+=(--deploy-deps-only "$appdir/usr/plugins/$plugin")
    done
    [ -f "$appdir/usr/plugins/platforms/libqxcb.so" ] || { echo "Qt xcb platform plugin not found in $qtplugins" >&2; return 1; }
    printf '[Paths]\nPrefix = ..\nPlugins = plugins\n' > "$appdir/usr/bin/qt.conf"

    # NO_STRIP: linuxdeploy's bundled binutils cannot read current .relr.dyn sections.
    NO_STRIP=1 "$LINUXDEPLOY" --appdir "$appdir" \
        -e "$appdir/usr/bin/fifa99" -e "$appdir/usr/bin/fifa99-launcher" -e "$appdir/usr/bin/golazo99-setup" \
        -d "$appdir/usr/share/applications/io.github.fifa99native.Launcher.desktop" \
        -i "$appdir/usr/share/icons/hicolor/256x256/apps/io.github.fifa99native.Launcher.png" \
        --exclude-library 'libvulkan.so*' "${args[@]}" "${@:3}"
    f99_licenses "$appdir"

    # Never ship FIFA 99 content. The one exception is the model packs (docs/MODELS.md).
    if find "$appdir" -path '*/share/fifa99-native/models' -prune -o \( -iname '*.big' -o -iname '*.fsh' -o -iname '*.dbi' -o -iname 'fifa99.exe' -o -iname 'fifa99.ico' \) -print | grep -q .; then
        echo "refusing to package: original game files found in $appdir" >&2
        return 1
    fi
    if find "$appdir" -name 'libvulkan.so*' | grep -q .; then
        echo "refusing to package: the Vulkan loader must come from the host" >&2
        return 1
    fi
}
