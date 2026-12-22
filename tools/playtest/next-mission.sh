#!/usr/bin/env bash
# After a passed mission the next contact often appears only after one or more phone calls. Answers every
# call that rings and jumps to the first contact there is. Usage: next-mission.sh [SECONDS] [calls]   (default 100;
# calls: only answer, do not jump, e.g. to save a checkpoint before the contact)
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; H="${GCIV_RIG:-/tmp/gciv-rig}/raw/host-plugin.log"
calls() { grep -c "runs spcellphonecalling" "$H" || true; }
seen=$(calls); end=$((SECONDS + ${1:-100})); try=0
bash "$R" answer MissionHost >/dev/null || true # one may be ringing already
while (( SECONDS < end )); do
  if (( $(calls) > seen )); then
    seen=$(calls); sleep 2; bash "$R" answer MissionHost >/dev/null || true; echo "answered a call"; sleep 3
  elif [[ "${2:-}" != calls ]] && (( SECONDS >= try )); then
    try=$((SECONDS + 12)); n=$(wc -l < "$H")
    bash "$R" hold MissionHost 0.5 ctrl+F12 >/dev/null; sleep 1
    if tail -n +"$((n + 1))" "$H" | grep "Playtest: jump"; then exit 0; fi
  else sleep 1; fi
done
[[ "${2:-}" != calls ]] || exit 0
echo "no contact yet"; exit 1
