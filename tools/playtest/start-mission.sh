#!/usr/bin/env bash
# From a checkpoint next to a contact marker: start the mission and skip its opening cutscene on
# both clients. Usage: start-mission.sh   (about 40 s)
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; raw="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw"
H=$raw/host-plugin.log; P=$raw/partner-plugin.log
wait_for() { for _ in $(seq "$3"); do grep -q "$1" "$2" && return 0; sleep 0.5; done; return 1; }
bash "$R" hold MissionHost 0.6 ctrl+F12 >/dev/null
wait_for "Partner cutscene .* PLAYING" "$P" 60 || { echo "no cutscene started"; exit 1; }
sleep 9 # the game ignores the skip key in the first seconds
for _ in 1 2 3 4 5; do bash "$R" key MissionHost key space; wait_for "Host cutscene ended" "$H" 4 && break; done
sleep 2
for _ in 1 2 3; do bash "$R" key MissionPartner key space; wait_for "teardown & regroup complete" "$P" 10 && break; done
sleep 3
grep "Host cutscene ended" "$H" | tail -n1; grep "teardown & regroup complete" "$P" | tail -n1
