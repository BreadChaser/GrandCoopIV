#!/usr/bin/env bash
# The Host warps his car across town with the Partner in it: does the Partner still sit in it?
# Usage: test-warp-passenger.sh [TIMES] [keep]   (about 20 s each; keep: both already sit in the vehicle, e.g.
# the truck of "Rigged to Blow", which loads slowly). Only in a mission does the Host call the Partner along.
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; P=$root/raw/partner-plugin.log
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1) || { echo "the rig is not running"; exit 1; }
goto() {
  nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1" "$root/MissionHost/game/plugins/playtest-goto.txt"
  bash "$R" hold MissionHost 0.4 ctrl+F1 >/dev/null
}
seated() { bash "$R" hold MissionPartner 0.4 F8 >/dev/null; sleep 1.5; grep "Toast" "$P" | tail -n1 | grep -q "Already riding"; }
if [[ "${2:-}" != keep ]]; then
  goto "1338 -835 8.5"; sleep 6; bash "$R" hold MissionHost 0.4 ctrl+F11 >/dev/null; sleep 4
  bash "$R" hold MissionPartner 0.5 F11 >/dev/null; sleep 5
fi
bad=0
for i in $(seq "${1:-2}"); do
  seated || seated || { echo "the Partner did not get in before warp $i"; exit 1; }
  if (( i % 2 )); then goto "1332 60 31"; else goto "1338 -835 8.5"; fi
  sleep 11
  if seated; then echo "warp $i: still seated"; else echo "warp $i: LEFT BEHIND"; bad=1; bash "$R" look "warp-passenger-$i" >/dev/null; fi
done
exit $bad
