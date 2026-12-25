#!/usr/bin/env bash
# "Rigged to Blow" from rig/roman9-passed.save (25 s after joining) to the explosion, the Partner stays in the garage.
# The drives are skipped by jumps. Checks: the new floor, fire and smoke, the scene. Usage: play-truck-bomb.sh [truck]
# (about 2.5 min; truck: the mission runs and the players stand by the truck already)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; R="$here/rig.sh"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; H=$root/raw/host-plugin.log; P=$root/raw/partner-plugin.log
h() { bash "$R" hold MissionHost "$@" >/dev/null; }; p() { bash "$R" hold MissionPartner "$@" >/dev/null; }
goto() { nsenter -t "$(pgrep -f "$1.game.GTAIV.exe" | head -1)" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$2" "$root/$1/game/plugins/playtest-goto.txt"; bash "$R" hold "$1" 0.4 ctrl+F1 >/dev/null; }
driving() { tail -300 "$root/raw/server.log" | grep -a "role=HOST.*T:CORE" | tail -n1 | grep -q " s=-1 "; }
[[ "${1:-}" == truck ]] || bash "$here/start-mission.sh" | tail -n1
n=$(wc -l < "$P")
[[ "${1:-}" == truck ]] || { h 0.5 ctrl+F12; sleep 6; }
for spot in "1146 289 29.8" "1137.5 282 29.8" "1137.5 289 29.8" "1146 289 29.8"; do goto MissionHost "$spot"; sleep 4; h 1 f
  for _ in $(seq 14); do sleep 1; driving && break 2; done; done
driving || { echo "the Host did not get into the truck"; exit 1; }
sleep 4; p 0.5 F8; sleep 4
for _ in 1 2 3; do h 0.5 ctrl+F12; sleep 6; goto MissionPartner "621 1481 12.6"; sleep 2; p 0.3 ctrl+F5
  bash "$R" key MissionHost key e >/dev/null; for _ in $(seq 12); do sleep 1; tail -n +"$n" "$P" | grep -q "SWAP_NEAREST.*0x259A4D1F r" && break 2; done; done
sleep 2; bash "$R" look bomb1 >/dev/null; sleep 6; bash "$R" look bomb2 >/dev/null
tail -n +"$n" "$P" | grep -E "SwapFooting|ScriptEffect|CRASH:" | cut -c1-130
grep "ScriptEffect" "$H" | tail -n 8 | cut -c1-150
