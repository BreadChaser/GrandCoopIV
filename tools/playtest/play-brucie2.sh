#!/usr/bin/env bash
# "Easy as Can Be" from rig/brucie1-passed.save (or free roam with Brucie's marker): starts it, takes both players
# to the car and gets them in. Shortcut: jumps to the car. Usage: play-brucie2.sh   (about 90 s)
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; raw="${GCIV_RIG:-/tmp/gciv-rig}/raw"; H=$raw/host-plugin.log; P=$raw/partner-plugin.log
since() { tail -n +"$n" "$1"; }
h() { bash "$R" hold MissionHost "$@" >/dev/null; }; p() { bash "$R" hold MissionPartner "$@" >/dev/null; }
n=$(wc -l < "$H"); for _ in 1 2 3; do h 0.5 ctrl+F12; sleep 6; since "$H" | grep -q "runs brucie2" && break; done
for _ in $(seq 20); do since "$H" | grep -q "Host cutscene started" && break; sleep 1; done; sleep 9
for _ in 1 2 3 4 5; do bash "$R" key MissionHost key space >/dev/null; sleep 2.5; since "$H" | grep -q "Host cutscene ended" && break; done; sleep 2
n=$(wc -l < "$P"); for _ in 1 2 3 4; do bash "$R" key MissionPartner key space >/dev/null; sleep 3; since "$P" | grep -q "teardown & regroup" && break; done; sleep 4
h 0.4 ctrl+F12; sleep 8; p 0.3 F11; sleep 4
echo "at the car: $(tail -300 "$raw/server.log" | grep -a "role=HOST.*T:CORE" | tail -n1 | grep -o 'pos=([^)]*)')"
# into the car: the marker of the car itself is the first one
h 0.4 ctrl+F12; sleep 5; p 0.3 F11; h 0.3 ctrl+F5; h 1 f; sleep 5
for _ in 1 2 3 4; do p 0.4 F8; sleep 1.5; grep Toast "$P" | tail -n1 | grep -qE "Seated|Already" && break; done
grep Toast "$P" | tail -n1
