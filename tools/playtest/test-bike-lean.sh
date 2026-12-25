#!/usr/bin/env bash
# Does a motorbike lean on the Partner's screen? Host and Partner ride one on an open street; prints
# how far the copy is off while the bike leans, and takes a picture of both. Usage: test-bike-lean.sh [X Y Z]
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; P="$root/raw/partner-plugin.log"
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1) || { echo "the rig is not running"; exit 1; }
put() { nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$2" "$root/MissionHost/game/plugins/$1"; }
key() { bash "$R" key MissionHost "$@" > /dev/null; }
put playtest-car.txt pcj; put playtest-goto.txt "${*:-1338 -835 8.5}"
bash "$R" hold MissionHost 0.4 ctrl+F1; sleep 6; bash "$R" hold MissionHost 0.4 ctrl+F11; sleep 4
bash "$R" hold MissionPartner 0.5 F8; sleep 6; put playtest-car.txt ""
n=$(wc -l < "$P"); key keydown w; sleep 1.6; key keydown a; sleep 0.8; bash "$R" look lean > /dev/null; sleep 0.4; key keyup a; key keyup w
# The trace reads the copy before it is posed, when its physics has just righted it: its lean is only in the picture.
tail -n +"$n" "$P" | grep CarMotion | sed -E 's/.* off=([0-9.]+).* wantlean=(-?[0-9]+).*/\1 \2/' |
  awk '{w=$2<0?-$2:$2; if(w>=7){n++; s+=$1; if($1>m)m=$1; if(w>t)t=w}} END{if(!n){print "the bike never leaned"; exit 1} printf "leaning up to %d deg: copy off by %.2f m on average, %.2f m at most\n", t, s/n, m}'
echo "compare the lean on both screens: $root/captures/look-lean.jpg"
