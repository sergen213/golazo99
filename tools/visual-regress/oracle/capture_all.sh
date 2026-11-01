#!/bin/sh
# Capture the original-game reference set (640x480, THRASH D3D driver d3da.dll -> wine ddraw/wined3d -> llvmpipe)
# headless on a private Xvfb, driven by XTEST input. Run setup_prefix.sh first. ~4 minutes.
# Shots: legal title match_select options friendly_team_select stadium_select controller_select
#        pause_menu pause_camera_select cam_{1..8}_{tele,sideline,action,end,stadium,shoulder,ball,tower}
set -e
. "$(dirname "$0")/common.sh"
xdpyinfo >/dev/null 2>&1 || { Xvfb "$DISPLAY" -screen 0 1024x768x24 -nolisten tcp >/dev/null 2>&1 & XVFB=$!; sleep 2; }
cleanup() { wineserver -k 2>/dev/null || true; [ -n "$XVFB" ] && kill "$XVFB" 2>/dev/null || true; }
trap cleanup EXIT INT TERM
(cd "$O/game" && exec wine FIFA99.EXE -d3d) >"$O/wine.log" 2>&1 &

# legal screen is up for ~5 s after the first frames; later boot frames are the letterboxed intro videos:
# keep the non-uniform boot frame (not the bare wine desktop) with the fewest black pixels
i=0; while [ $i -lt 30 ]; do i=$((i+1)); sleep 0.5; cap "boot_$i" 2>/dev/null || true; done
best=$(python3 -c "
import sys, numpy as np; from PIL import Image
L = {f: np.asarray(Image.open(f).convert('L')) for f in sys.argv[1:]}
print(min((f for f in L if L[f].std() > 20), key=lambda f: (L[f] < 8).sum()))" "$SHOTS"/boot_*.png)
cp "$best" "$SHOTS/legal.png"; rm -f "$SHOTS"/boot_*.png
xdotool windowfocus "$(xdotool search --name '^FIFA 99$' | head -1)"
key Return; sleep 4; park; cap title                         # skip the intro video -> title
key Return; sleep 3; park; cap match_select
click 430 175; sleep 3; park; cap options                     # Options hexagon
click 558 467; sleep 3                                        # back
click 120 205; sleep 3                                        # Friendly hexagon
for _ in 1 2 3; do click 575 292; done                        # away country England -> France -> Germany -> Italy (AC Milan)
sleep 1; park; cap friendly_team_select
click 602 467; sleep 3; park; cap stadium_select              # default stadium: Manchester (home ground)
click 602 467; sleep 3
key Left; sleep 0.5; park; cap controller_select              # keyboard -> Manchester Utd
click 602 467; sleep 16                                       # loading + walk-out; the human home side waits at kick-off
# each camera: pause -> Camera Select -> row -> Back -> Resume -> capture (clock must read 00:00)
n=0
for c in tele sideline action end stadium shoulder ball tower; do
  n=$((n+1)); y=$(echo "180 208 236 264 293 323 352 381" | cut -d' ' -f$n)
  key Escape; sleep 1.2
  [ $n = 1 ] && { move 636 476; cap pause_menu; }
  click 320 229; sleep 1.2
  [ $n = 1 ] && { move 636 476; cap pause_camera_select; }
  click 320 "$y"; sleep 0.8
  click 432 457; sleep 1.2
  click 320 179; move 636 476; sleep 1.5
  cap "cam_${n}_$c"
done
echo "shots in $SHOTS"
