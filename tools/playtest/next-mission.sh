#!/usr/bin/env bash
# After a passed mission the next contact often appears only after one or more phone calls. Answers every
# story call that rings and jumps to the first contact there is. Usage: next-mission.sh [SECONDS] [calls]   (default 100;
# calls: only answer, do not jump, e.g. to save a checkpoint before the contact)
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; H="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw/host-plugin.log"
calls() { grep -c "runs spcellphonecalling" "$H" || true; }
seen=$(calls); end=$((SECONDS + ${1:-100})); try=0
while (( SECONDS < end )); do
  if (( $(calls) > seen )); then
    seen=$(calls); sleep 2
    # A friend who wants to go out (text table FC...) starts an evening with him instead of the story.
    if grep "Host g_TheText\[6\]" "$H" | tail -n1 | grep -q "'FC"; then
      # Pick up and say no: a call that is ignored comes again every minute, and no story call gets through.
      # Any mouse click is "Answer" and "Yes", Backspace is "Ignore" and "No".
      bash "$R" answer MissionHost >/dev/null || true
      for _ in $(seq 12); do sleep 1; grep "conv#" "$H" | tail -n1 | grep -q "GETCALL_.*_FIRST" && break; done; sleep 6
      bash "$R" key MissionHost key BackSpace >/dev/null; echo "a friend's invitation, said no"; sleep 6
      continue
    fi
    bash "$R" answer MissionHost >/dev/null || true; echo "answered a story call"; sleep 3
  elif [[ "${2:-}" != calls ]] && (( SECONDS >= try )); then
    try=$((SECONDS + 12)); n=$(wc -l < "$H")
    bash "$R" hold MissionHost 0.5 ctrl+F12 >/dev/null; sleep 1
    if tail -n +"$((n + 1))" "$H" | grep "Playtest: jump"; then exit 0; fi
  else sleep 1; fi
done
[[ "${2:-}" != calls ]] || exit 0
echo "no contact yet"; exit 1
