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
click 602 467
# Loading and the walk-out vary with the Wine renderer. Escape during the walk-out
# skips it, so subsequent menu clicks would send gameplay input instead.
clock_signature() {
  python3 - "$SHOTS/$1.png" <<'EOF'
from PIL import Image
import hashlib, sys
im = Image.open(sys.argv[1]).convert("RGB")
if any(im.getpixel((x, 10)) != (165, 162, 132) for x in (10, 25, 75)):
    sys.exit(1)
if sys.argv[1].endswith("/kickoff.png"):
    # The clock is already visible during the walk-out. Wait for the yellow
    # controlled-player marker at the centre spot, not the intro overlay.
    centre = im.crop((290, 210, 350, 290))
    if sum(r > 175 and g > 160 and b < 95 for r, g, b in centre.getdata()) < 15:
        sys.exit(1)
print(hashlib.sha256(im.crop((40, 6, 76, 20)).tobytes()).hexdigest())
EOF
}
i=0
until cap kickoff && kickoff_clock=$(clock_signature kickoff); do
  i=$((i+1))
  if [ "$i" -ge 90 ]; then echo "kickoff scoreboard not visible" >&2; exit 1; fi
  sleep 1
done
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
  if [ "$(clock_signature "cam_${n}_$c")" != "$kickoff_clock" ]; then
    echo "missing scoreboard or clock advanced during camera capture: $c" >&2
    exit 1
  fi
done
echo "shots in $SHOTS"
