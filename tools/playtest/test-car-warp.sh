#!/usr/bin/env bash
# Warps the Host's car (menu warp code) back and forth between a spot and an open street, and says
# whether it stands on its wheels. Host must be in a car. Usage: test-car-warp.sh X Y Z [TIMES]
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; log=$root/raw/host-plugin.log
goto() {
  local pid; pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1)
  nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1" "$root/MissionHost/game/plugins/playtest-goto.txt"
  bash "$R" hold MissionHost 0.4 ctrl+F1 >/dev/null; sleep 5
}
for i in $(seq "${4:-3}"); do
  goto "1332 60 31"
  n=$(wc -l < "$log"); goto "$1 $2 $3"
  echo "== warp $i"; tail -n +"$((n + 1))" "$log" | grep "FadeRegroup: car\|Playtest: car warp\|Landing:" | cut -c1-150 || echo "no landing logged"
done
bash "$R" look car-warp >/dev/null
