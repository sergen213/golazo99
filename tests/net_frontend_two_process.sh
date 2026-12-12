#!/bin/sh
# Two fifa99 front ends on one machine go through the MLTIPLYR lobby (0x4FBA58): the host picks Network and INIT,
# the client finds the game and JOINs, the host presses IC03 (start event 0x20000 -> the host starts the session and
# both front ends run lockstep on its frames from Match Select on). The host plays Friendly -> FTEAM -> FSTADIUM ->
# FCONTROL, where each machine's keyboard picks a side through the Controller Select table (host left = home, client
# right = away, SM_CONTROLLER_SELECT 0x465EDA), then IC03 -> FLOAD: both request the same match on the same frame and
# run it lockstep headless. Controller bindings, seed and the final state hashes must match.
# Usage: net_frontend_two_process.sh <fifa99> <game dir> [direct|lan|internet|code]
#   direct: the client asks 127.0.0.1:PORT by unicast (--net-join); lan: LAN broadcast discovery only (both on the
#   Network type, where a fresh user dir opens); internet / code: both on the Internet type (Network -> Serial ->
#   Internet), the client types 127.0.0.1:PORT / its join code into the address box and JOINs (router mapping and
#   STUN off: F99_NET_P2P=0).
# Every step waits for a state (log line, list rows, screen, table), not for a fixed time.
exe=$1 game=$2 mode=${3:-direct}
[ -n "$game" ] && [ -d "$game" ] || { echo "F99_GAME_DIR unset: skipping"; exit 77; }
dir=$(mktemp -d)
trap 'kill $hpid 2>/dev/null; rm -rf "$dir"' EXIT
mkdir -p "$dir/h" "$dir/c"
set -- --scene frontend --fe-start MLTIPLYR --game-dir "$game" --match-ticks 300 --width 320 --height 240
physics=jolt preference=original
case $mode in lan|code) physics=original preference=jolt ;; esac
# GAML lists the games found (0x4FB3C4), NAM2 the machines of the joined game (0x4FB598); IC03 is enabled once two
# machines are in and 0x32 cs passed.
host='click:INIT;waitrows:NAM2,2,60000;sleep:700;click:IC03;waitscreen:MATCHSEL,10000;sleep:300;click:FRBN;waitscreen:FTEAM,30000;click:IC03;waitscreen:FSTADIUM,30000;click:IC03;waitscreen:FCONTROL,30000;key:FEJ_LEFT;waitpicks:2,30000;click:IC03;waitmatch:60000'
client='waitrows:GAML,1,60000;clickxy:160,228;wait:2;click:JOIN;waitscreen:MATCHSEL,60000;waitscreen:FCONTROL,60000;key:FEJ_RIGHT;waitmatch:60000'
# The host binds an ephemeral lobby port (parallel runs never collide); the client browses / asks that port (its
# own bind to it fails, so it browses from an ephemeral port).
case $mode in internet|code) host="click:BTR1;wait:2;click:BTR1;wait:2;$host" ;; esac
XDG_DATA_HOME="$dir/h" F99_CONFIG="$dir/h.ini" F99_NET_P2P=0 "$exe" "$@" --mode original --ball-physics "$physics" --net-port 0 --fe-script "$host" --screenshot "$dir/host.png" > "$dir/host.log" 2>&1 &
hpid=$!
i=0
until port=$(grep -o 'mltiplyr: UDP port [0-9]* open' "$dir/host.log" 2>/dev/null | head -1 | grep -o '[0-9][0-9]*'); [ -n "$port" ]; do
  i=$((i + 1))
  if [ $i -gt 600 ] || ! kill -0 $hpid 2>/dev/null; then echo "host did not open a UDP port"; cat "$dir/host.log"; exit 1; fi
  sleep 0.1
done
join=
[ "$mode" = direct ] && join="--net-join 127.0.0.1:$port"
if [ "$mode" = internet ] || [ "$mode" = code ]; then
  target=127.0.0.1:$port
  # join code: the host logs one for 127.0.0.1 with its game's key once it hosts (F99_NET_P2P=0)
  if [ "$mode" = code ]; then
    i=0
    until target=$(grep -o 'mltiplyr: Join code [0-9A-Z-]*' "$dir/host.log" 2>/dev/null | head -1 | cut -d' ' -f4); [ -n "$target" ]; do
      i=$((i + 1))
      if [ $i -gt 600 ] || ! kill -0 $hpid 2>/dev/null; then echo "host logged no join code"; cat "$dir/host.log"; exit 1; fi
      sleep 0.1
    done
  fi
  client="click:BTR1;wait:2;click:BTR1;wait:2;click:ENAM;type:$target;key:FEJ_CR;wait:2;click:JOIN;${client#*click:JOIN;}"
fi
XDG_DATA_HOME="$dir/c" F99_CONFIG="$dir/c.ini" F99_NET_P2P=0 "$exe" "$@" --mode enhanced --ball-physics "$preference" --net-port "$port" $join --fe-script "$client" --screenshot "$dir/client.png" > "$dir/client.log" 2>&1
crc=$?
wait $hpid
hrc=$?
h=$(grep -o 'state hash [0-9a-f]*' "$dir/host.log" | tail -1)
c=$(grep -o 'state hash [0-9a-f]*' "$dir/client.log" | tail -1)
hc=$(grep -o 'controllers .*' "$dir/host.log" | tail -1)
cc=$(grep -o 'controllers .*' "$dir/client.log" | tail -1)
echo "$mode: host ($hrc): $h, $hc; client ($crc): $c, $cc"
if [ "$mode" = internet ] && ! grep -q "^address = $target" "$dir/c.ini"; then echo "address not saved to settings.ini"; cat "$dir/c.ini"; exit 1; fi
if [ $hrc -ne 0 ] || [ $crc -ne 0 ] || [ -z "$h" ] || [ "$h" != "$c" ] || [ "$hc" != "$cc" ] ||
   ! echo "$hc" | grep -q '^controllers m0s0hk0t1 m1s0ak0t1 seed' ||
   ! grep -q "net: physics $physics," "$dir/host.log" || ! grep -q "net: physics $physics," "$dir/client.log" ||
   ! grep -q 'ran 300 ticks' "$dir/host.log" || ! grep -q 'ran 300 ticks' "$dir/client.log"; then
  echo "--- host"; cat "$dir/host.log"; echo "--- client"; cat "$dir/client.log"
  exit 1
fi
