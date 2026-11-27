#!/usr/bin/env bash
# Profile matrix for docs/PERFORMANCE.md: fifa99 --scene match --perf-report in every configuration.
# usage: tools/perf/run_matrix.sh BUILD_DIR OUT_DIR [TICKS]   (F99_GAME_DIR must be set)
set -euo pipefail
bin="$1/app/fifa99"
out="$2"
ticks="${3:-900}"
mkdir -p "$out"
common=(--scene match --seed 1234 --match-ticks "$ticks")
orig=(--mode original --width 640 --height 480)
enh=(--mode enhanced --aspect wide --width 2560 --height 1440)

run() { # name, args...
    local name="$1"
    shift
    echo "== $name"
    "$bin" "${common[@]}" "$@" --perf-report "$out/$name.md" > "$out/$name.log" 2>&1 || { echo "FAILED ($?), see $out/$name.log"; return 0; }
    grep -E "state hash|full time|stopped" "$out/$name.log" | tail -1 || true
}

# Offscreen: every tick rendered and read back (the screenshot path).
run offscreen-640x480-original "${orig[@]}" --screenshot "$out/off_o.png" --no-audio
run offscreen-2560x1440-enhanced "${enh[@]}" --screenshot "$out/off_e.png" --no-audio
# Windowed on the desktop compositor: 30 Hz sim, render as fast as the present mode allows.
for pm in fifo mailbox immediate; do
    run "window-640x480-original-$pm" "${orig[@]}" --smoke --windowed --present "$pm"
    run "window-2560x1440-enhanced-$pm" "${enh[@]}" --smoke --windowed --present "$pm"
done
# Windowed through SDL's offscreen video driver (headless surface, no display needed).
for pm in fifo immediate; do
    SDL_VIDEO_DRIVER=offscreen run "sdloffscreen-640x480-original-$pm" "${orig[@]}" --smoke --windowed --present "$pm"
    SDL_VIDEO_DRIVER=offscreen run "sdloffscreen-2560x1440-enhanced-$pm" "${enh[@]}" --smoke --windowed --present "$pm"
done
