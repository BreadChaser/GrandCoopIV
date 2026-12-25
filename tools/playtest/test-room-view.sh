#!/usr/bin/env bash
# Does a Partner outside see the room the Host's scripted camera is in? Rig running, a mission
# active, Host indoors, Partner outside within 90 m. Usage: test-room-view.sh LABEL [DX DY DZ]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"
# Written from inside the rig: a change made below a mounted overlay is not seen by the game.
set_camera() { local pid; pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1)
  nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1" "$root/MissionHost/game/plugins/playtest-camera.txt"; }
label=${1:?label}; shift || true
trap 'set_camera off' EXIT
set_camera "${*:--1.5 -1.5 0.8}"; sleep 4
bash "$here/rig.sh" look "$label" >/dev/null
set_camera off; sleep 2
bash "$here/rig.sh" look "$label-after" >/dev/null
grep -h "Mission camera\|Playtest: camera" "$root"/raw/{host,partner}-plugin.log | sort | tail -8
