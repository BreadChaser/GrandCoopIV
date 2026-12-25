#!/usr/bin/env bash
# "Easy as Can Be" from rig/brucie1-passed.save (or free roam with Brucie's marker): starts it, takes both players
# to the car and gets them in. Shortcut: jumps to the car. Usage: play-brucie2.sh   (about 90 s)
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; raw="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw"; H=$raw/host-plugin.log; P=$raw/partner-plugin.log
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
# the ambush: stay alive, then the shortcut out of the alley and to the garage (the drive itself is skipped)
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1)
goto() { nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1" "${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/MissionHost/game/plugins/playtest-goto.txt"; h 0.4 ctrl+F1; }
for _ in 1 2 3; do sleep 3; h 0.3 ctrl+F5; done
goto "1063 212 31"; sleep 7; h 0.3 ctrl+F5; n=$(wc -l < "$H"); goto "871 -122 5.9"
# From here hands off: the closing scene walks Niko out of the garage.
for i in $(seq 12); do sleep 4; (( i == 2 )) && bash "$R" look brucie2-garage >/dev/null; since "$H" | grep "MissionResult" && exit 0; done
echo "no result 48 s after the delivery"; exit 1
