#!/usr/bin/env bash
# Loads a checkpoint and starts its mission N times; says how often a client crashed.
# Usage: repeat-start.sh SAVE [N]   (about 2.5 min each)
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; raw="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw"; bad=0
for i in $(seq "${2:-2}"); do
  if ! bash "$here/rig.sh" again "$1" > "$raw/again.txt" 2>&1; then bad=$((bad + 1)); tail -n2 "$raw/again.txt"; echo "start $i: the games did not come up, does not count"; continue; fi
  tail -n1 "$raw/again.txt"; sleep 2
  sleep 15; bash "$here/start-mission.sh" | tail -n1 | grep . | tee "$raw/start.txt"; sleep 4
  if ! grep -q . "$raw/start.txt" || grep -q "no cutscene" "$raw/start.txt"; then bad=$((bad + 1)); echo "start $i: the mission did not start, does not count"; continue; fi
  if grep -h "CRASH:" "$raw"/{host,partner}-plugin.log | cut -c1-90; then bad=$((bad + 1)); echo "start $i: CRASH"; else echo "start $i: ok"; fi
done
echo "done: $bad crashed or did not start, of ${2:-2} starts"
