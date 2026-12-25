#!/usr/bin/env bash
# "No Love Lost" (faustin4) from checkpoint rig/faustin3-passed.save up to the chase: both players in a car
# to the fairground, the Host walks onto the marker, skips the scene, gets on the bike and chases the
# biker with the Partner behind him. Usage: play-biker.sh   (after rig.sh again; about 90 s)
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; R="$here/rig.sh"; H="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw/host-plugin.log"
h() { bash "$R" hold MissionHost "$@"; }; p() { bash "$R" hold MissionPartner "$@"; }
mark() { n=$(($(wc -l < "$H") + 1)); }
seen() { tail -n +"$n" "$H" | grep -q "$1"; }
wait_for() { for _ in $(seq $(($2 * 5))); do seen "$1" && return 0; sleep 0.2; done; return 1; }
mark; bash "$here/start-mission.sh" || exit 1
h 0.6 ctrl+F11; sleep 4; p 0.6 F8; sleep 4
mark; bash "$R" key MissionHost key F7; sleep 0.4
bash "$R" key MissionHost key Down Down Down Down Down Down Down Down Return; sleep 0.4
bash "$R" key MissionHost key Down Return
if ! wait_for "cutscene started" 9; then
  bash "$R" key MissionHost key f; sleep 2.2
  for k in d d s w d a a; do h 0.6 $k; wait_for "cutscene started" 1 && break; done
fi
wait_for "cutscene started" 4 || { echo "the meeting did not start"; exit 1; }
sleep 6; for _ in 1 2 3 4 5 6; do h 0.4 space; wait_for "cutscene ended" 1 && break; done
mark
sleep 3.5 # until then the biker is not marked and the key would take the parked bike as the goal
for _ in 1 2 3 4 5; do h 0.35 ctrl+F6; wait_for "Playtest: chase" 1 && break; done
p 0.4 space; sleep 2.5; p 0.4 F11; sleep 3; bash "$R" look chase >/dev/null
tail -n +"$n" "$H" | grep "following\|chase\|chasing\|MissionResult" | cut -c1-120
