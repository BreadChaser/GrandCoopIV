#!/usr/bin/env bash
# Host and Partner sit in one car, the Host rams what is in front of him and behind him. Do the dents, parts and
# paint of the copy match? Prints the measured dents and takes a picture. Usage: test-crash-looks.sh [MODEL] [X Y Z]
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; root="${GCIV_RIG:-/tmp/gciv-rig}"; P=$root/raw/partner-plugin.log
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1) || { echo "the rig is not running"; exit 1; }
put() { nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$2" "$root/MissionHost/game/plugins/$1"; }
model=${1:-sultan}; shift || true; put playtest-car.txt "$model"; put playtest-goto.txt "${*:-1063 212 31}"
bash "$R" hold MissionHost 0.4 ctrl+F1 >/dev/null; sleep 5; bash "$R" hold MissionHost 0.4 ctrl+F11 >/dev/null; sleep 4
bash "$R" hold MissionPartner 0.5 F8 >/dev/null; sleep 6; put playtest-car.txt ""; n=$(wc -l < "$P")
bash "$R" hold MissionHost 5 w >/dev/null; bash "$R" hold MissionHost 3 s >/dev/null; bash "$R" hold MissionHost 3 w >/dev/null; sleep 5
bash "$R" look crash-looks >/dev/null
tail -n +"$n" "$P" | grep -E "VehicleDents|CRASH:" | cut -c1-120 | tail -12 || echo "no dents sent"
echo "compare: $root/captures/look-crash-looks.jpg"
