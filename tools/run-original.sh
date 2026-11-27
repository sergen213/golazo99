#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Play the original Windows FIFA 99 under Wine, for side-by-side comparison with the port (research only).
# First run builds $F99_PLAY (default ../generated/play): a copy of the installed rip + CD audio/video and
# its own wine prefix, set up the same way as the visual-regression oracle (docs/VISUAL_REGRESSION.md)
# but with sound on. The originals are only read; the oracle prefix is not touched.
#   F99_PLAY=dir     where the copy and prefix live
#   F99_SCALE=N      gamescope upscale factor of the 640x480 game (default 2; 0 = no gamescope)
#   F99_REGEN=1      rebuild the prefix registry (game copy and saves are kept)
# Extra arguments go to FIFA99.EXE. Needs wine, xvfb-run (first run only), optional gamescope.
set -e
ORACLE="$(cd "$(dirname "$0")/visual-regress/oracle" && pwd)"
ROOT="$(cd "$ORACLE/../../../.." && pwd)"
export F99_ORACLE="${F99_PLAY:-$ROOT/generated/play}"
if [ ! -d "$F99_ORACLE/prefix/drive_c" ] || [ "${F99_REGEN:-0}" = 1 ]; then
    "$ORACLE/setup_prefix.sh"
    # the oracle uses wine's null audio driver; restore the default one
    WINEPREFIX="$F99_ORACLE/prefix" WINEDEBUG=-all wine reg delete 'HKCU\Software\Wine\Drivers' /v Audio /f >/dev/null 2>&1 || true
    WINEPREFIX="$F99_ORACLE/prefix" wineserver -w
fi
rm -rf "$F99_ORACLE/shots" # created by common.sh, unused here

export WINEPREFIX="$F99_ORACLE/prefix" WINEDEBUG="${WINEDEBUG:--all}"
# winebus.sys off: host HID devices can show up as a phantom joystick that blocks the FE (see common.sh)
export WINEDLLOVERRIDES="${WINEDLLOVERRIDES:-winebus.sys=d}"
cd "$F99_ORACLE/game"
S="${F99_SCALE:-2}"
# the prefix runs a 640x480 wine virtual desktop; gamescope scales it up
if [ "$S" != 0 ] && command -v gamescope >/dev/null; then
    exec gamescope -w 640 -h 480 -W $((640 * S)) -H $((480 * S)) -S fit -- wine FIFA99.EXE -d3d "$@"
fi
exec wine FIFA99.EXE -d3d "$@"
