#!/bin/sh
# Two fifa99 processes on loopback play the same headless lockstep match; their final sim state
# hashes must be equal. Usage: net_two_process.sh <fifa99> <game dir>
exe=$1 game=$2 physics=${3:-jolt} preference=${4:-original}
[ -n "$game" ] && [ -d "$game" ] || { echo "F99_GAME_DIR unset: skipping"; exit 77; }
dir=$(mktemp -d)
trap 'kill $hpid 2>/dev/null; rm -rf "$dir"' EXIT
printf '0 0 21\n40 0 0\n90 0 40\n' > "$dir/host.txt"  # host: up+pass, release, shoot
printf '0 0 8\n60 0 100\n120 0 0\n' > "$dir/join.txt" # client: left, sprint, release
set -- --scene match --game-dir "$game" --match-ticks 600 --seed 7
# the host binds an ephemeral port (parallel runs never collide); the client joins the port it logs
XDG_DATA_HOME="$dir/h" F99_CONFIG="$dir/h.ini" "$exe" "$@" --mode original --ball-physics "$physics" --weather r --tie-break 1 --net-port 0 --net-host --match-input "$dir/host.txt" > "$dir/host.log" 2>&1 &
hpid=$!
i=0
until port=$(grep -o 'hosting on UDP port [0-9]*' "$dir/host.log" 2>/dev/null | grep -o '[0-9]*$'); [ -n "$port" ]; do
  i=$((i + 1))
  if [ $i -gt 600 ] || ! kill -0 $hpid 2>/dev/null; then echo "host did not open a UDP port"; cat "$dir/host.log"; exit 1; fi
  sleep 0.1
done
XDG_DATA_HOME="$dir/c" F99_CONFIG="$dir/c.ini" "$exe" "$@" --mode enhanced --ball-physics "$preference" --weather c --net-port "$port" --net-join "127.0.0.1:$port" --match-input "$dir/join.txt" > "$dir/join.log" 2>&1
jrc=$?
wait $hpid
hrc=$?
h=$(grep -o 'state hash [0-9a-f]*' "$dir/host.log")
j=$(grep -o 'state hash [0-9a-f]*' "$dir/join.log")
echo "host ($hrc): $h"; echo "join ($jrc): $j"
if [ $hrc -ne 0 ] || [ $jrc -ne 0 ] || [ -z "$h" ] || [ "$h" != "$j" ] ||
   ! grep -q "net: physics $physics, surface 2, tie-break 1" "$dir/host.log" ||
   ! grep -q "net: physics $physics, surface 2, tie-break 1" "$dir/join.log"; then
  echo "--- host"; cat "$dir/host.log"; echo "--- join"; cat "$dir/join.log"
  exit 1
fi
grep -q 'ran 600 ticks' "$dir/host.log" && grep -q 'ran 600 ticks' "$dir/join.log"
