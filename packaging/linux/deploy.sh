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
    python3 "$ROOT/packaging/bundle-notices.py" "$appdir" linux "$qtplugins"
}
