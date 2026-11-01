# Shared settings for the original-game reference capture (research only, see docs/VISUAL_REGRESSION.md).
# Everything lives under $F99_ORACLE (never in the repo, never in original/): copied install, wine prefix, shots.
ROOT=$(cd "$(dirname "$0")/../../../.." && pwd)              # /mnt/.../FIFA99 (parent of the repo)
O=${F99_ORACLE:-$ROOT/generated/oracle}
RIP=${F99_RIP:-$ROOT/original/rip/FIFA_99}                    # installed copy (patch 1.1, CD check already neutralised)
CD=${F99_CD:-$ROOT/original/iso/extracted}                    # CD tree: full audio/video (the rip has stubs)
export DISPLAY=${F99_ORACLE_DISPLAY:-:77}                     # private Xvfb, never the user's desktop
export WINEPREFIX=$O/prefix WINEDEBUG=${WINEDEBUG:--all}
# winebus.sys disabled: host HID devices showed up as a phantom joystick whose held buttons made the FE ignore
# mouse clicks on Controller Select (the match could not be started).
export WINEDLLOVERRIDES="winebus.sys=d"
SHOTS=$O/shots
mkdir -p "$SHOTS"

desktop() { xdotool search --name 'Wine Desktop$' 2>/dev/null | head -1; }

# cap NAME: screenshot the 640x480 wine virtual desktop (retries: import can race a page flip)
cap() {
  for _ in 1 2 3 4 5 6; do
    w=$(desktop); [ -n "$w" ] && import -window "$w" "$SHOTS/$1.png" 2>/dev/null && return 0; sleep 0.3
  done
  echo "cap failed: $1" >&2; return 1
}

# key KEY...: XTEST key taps (80 ms) to the focused game window
key() { for k in "$@"; do xdotool keydown "$k"; sleep 0.08; xdotool keyup "$k"; sleep 0.6; done; }

# move X Y / click X Y: pointer in 640x480 game coordinates (the FE is mouse driven)
move() { xdotool mousemove --window "$(desktop)" "$1" "$2"; sleep 0.7; }
click() { move "$1" "$2"; xdotool mousedown 1; sleep 0.1; xdotool mouseup 1; sleep 0.4; }
park() { move 2 478; }                                        # the game draws its own cursor; keep it in a corner
