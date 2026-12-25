#!/usr/bin/env bash
# From the Crime-and-Punishment save: Little Jacob's mission the normal way up to the drive with him
# (contact marker, cutscene, car, autodrive). Then watch his car dialogue on both screens.
set -euo pipefail
R="bash $(cd "$(dirname "$0")" && pwd)/rig.sh"; raw=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw
wait_log() { for _ in $(seq 1 "$2"); do grep -q "$1" "$raw/host-plugin.log" && return; sleep 0.5; done; echo "no '$1' on the Host" >&2; exit 1; }
sleep 8; $R hold MissionHost 0.6 ctrl+F12
wait_log "Host cutscene started" 40
wait_log "Host cutscene ended" 160
wait_log "l0='LJ1_BB'" 60
$R hold MissionHost 0.6 ctrl+F11; sleep 8; $R hold MissionHost 0.6 ctrl+F6
