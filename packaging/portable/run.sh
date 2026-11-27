#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Portable FIFA 99 Native: runs the bundled launcher (or the game when invoked as ./fifa99).
HERE="$(dirname "$(readlink -f "$0")")"
case "$(basename "$0")" in
    fifa99) exec "$HERE/usr/bin/fifa99" "$@" ;;
    *) exec "$HERE/usr/bin/fifa99-launcher" "$@" ;;
esac
