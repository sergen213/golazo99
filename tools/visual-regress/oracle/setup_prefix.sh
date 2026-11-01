#!/bin/sh
# Build the research copy: $F99_ORACLE/game (copy of the installed rip + CD audio/video) and a wine prefix
# with the game's registry keys (docs/RESEARCH.md). Originals are only read. Needs wine, Xvfb.
set -e
. "$(dirname "$0")/common.sh"
[ -d "$O/game" ] || { cp -a "$RIP" "$O/game"; chmod -R u+w "$O/game"; }
# the rip's speech/music/video are 1.6 KB stubs: copy the CD versions over them (case-insensitive match)
python3 - "$CD/DATA" "$O/game/data" <<'EOF'
import os, shutil, sys
src, dst = sys.argv[1:]
for root, _, files in os.walk(src):
    rel = os.path.relpath(root, src)
    if rel.split(os.sep)[0].upper() not in ("AUDIO", "VIDEO"):
        continue
    d = dst
    for part in rel.split(os.sep):
        ex = [e for e in os.listdir(d) if e.lower() == part.lower()]
        d = os.path.join(d, ex[0] if ex else part.lower())
        os.makedirs(d, exist_ok=True)
    for f in files:
        ex = [e for e in os.listdir(d) if e.lower() == f.lower()]
        t, s = os.path.join(d, ex[0] if ex else f), os.path.join(root, f)
        if not os.path.exists(t) or os.path.getsize(t) != os.path.getsize(s):
            shutil.copyfile(s, t); os.chmod(t, 0o644)
EOF
if [ ! -d "$WINEPREFIX/drive_c" ]; then
  xvfb-run -a wineboot -i >/dev/null 2>&1 || true
  wineserver -w
fi
# drives: F: = game copy, D: = CD tree (cdrom); drop wine's auto-mapped host drives
for l in "$WINEPREFIX"/dosdevices/*; do case "$(basename "$l")" in c:|z:) ;; [a-z]:|[a-z]::) rm -f "$l" ;; esac; done
ln -sfn "$O/game" "$WINEPREFIX/dosdevices/f:"
ln -sfn "$CD" "$WINEPREFIX/dosdevices/d:"
cat > "$O/fifa99.reg" <<'EOF'
REGEDIT4

[HKEY_LOCAL_MACHINE\SOFTWARE\EA SPORTS\FIFA 99]
"Install Dir"="F:\\"
"CD Drive"="D:"
"Language"="english"
"3D Card"="Direct3D"
"3D Device Description"="Direct3D"
"D3D Device"="Direct3D HAL"
"Group"="d3d"
"Hardware Acceleration"="1"
"Thrash Driver"="dxa"
"Thrash Resolution"="640x480"
"Triple Buffer"="0"

[HKEY_LOCAL_MACHINE\Software\Wine\Drives]
"d:"="cdrom"

[HKEY_CURRENT_USER\Software\Wine\Drivers]
"Audio"=""

[HKEY_CURRENT_USER\Software\Wine\Explorer]
"Desktop"="Default"

[HKEY_CURRENT_USER\Software\Wine\Explorer\Desktops]
"Default"="640x480"
EOF
wine regedit "$O/fifa99.reg" 2>/dev/null
wineserver -w
echo "oracle ready: $O"
