#!/bin/sh
# Two fifa99 processes on loopback play the same headless lockstep match; their final sim state
# hashes must be equal. Usage: net_two_process.sh <fifa99> <game dir>
exe=$1 game=$2
[ -n "$game" ] && [ -d "$game" ] || { echo "F99_GAME_DIR unset: skipping"; exit 77; }
port=$((20000 + $$ % 20000))
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
printf '0 0 21\n40 0 0\n90 0 40\n' > "$dir/host.txt"  # host: up+pass, release, shoot
printf '0 0 8\n60 0 100\n120 0 0\n' > "$dir/join.txt" # client: left, sprint, release
common="--scene match --game-dir $game --match-ticks 600 --seed 7 --net-port $port"
F99_CONFIG=/nonexistent "$exe" $common --net-host --match-input "$dir/host.txt" > "$dir/host.log" 2>&1 &
hpid=$!
sleep 1
F99_CONFIG=/nonexistent "$exe" $common --net-join 127.0.0.1:$port --match-input "$dir/join.txt" > "$dir/join.log" 2>&1
jrc=$?
wait $hpid
hrc=$?
h=$(grep -o 'state hash [0-9a-f]*' "$dir/host.log")
j=$(grep -o 'state hash [0-9a-f]*' "$dir/join.log")
echo "host ($hrc): $h"; echo "join ($jrc): $j"
if [ $hrc -ne 0 ] || [ $jrc -ne 0 ] || [ -z "$h" ] || [ "$h" != "$j" ]; then
  echo "--- host"; cat "$dir/host.log"; echo "--- join"; cat "$dir/join.log"
  exit 1
fi
grep -q 'ran 600 ticks' "$dir/host.log" && grep -q 'ran 600 ticks' "$dir/join.log"
