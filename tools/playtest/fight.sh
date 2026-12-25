#!/usr/bin/env bash
# Both players stand and shoot at whoever fights them (Ctrl+F4), the Host gets health every 4 s. Ends when nobody is
# left for 3 rounds, or after SECONDS. Prints kills and who was shot at. Usage: fight.sh [SECONDS]   (default 60)
set -uo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; raw="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}/raw"; H=$raw/host-plugin.log; P=$raw/partner-plugin.log
h0=$(wc -l < "$H"); p0=$(wc -l < "$P"); end=$((SECONDS + ${1:-60})); quiet=0; heal=0
while (( SECONDS < end && quiet < 3 )); do
  if (( SECONDS >= heal )); then heal=$((SECONDS + 4)); bash "$R" hold MissionHost 0.25 ctrl+F5 >/dev/null; fi
  h=$(wc -l < "$H"); p=$(wc -l < "$P")
  bash "$R" hold MissionPartner 0.6 ctrl+F4 >/dev/null & bash "$R" hold MissionHost 0.6 ctrl+F4 >/dev/null; wait; sleep 1
  if tail -n +"$((h + 1))" "$H" | grep -q "aimshot ped" || tail -n +"$((p + 1))" "$P" | grep -q "aimshot ped"; then quiet=0; else quiet=$((quiet + 1)); fi
  tail -n +"$((h0 + 1))" "$H" | grep "MissionResult" && break
done
bash "$R" hold MissionHost 0.25 ctrl+F5 >/dev/null
hl=$(tail -n +"$((h0 + 1))" "$H"); pl=$(tail -n +"$((p0 + 1))" "$P"); n() { grep -cE "$2" <<<"$1" || true; }
echo "Host shot $(n "$hl" 'aimshot result.*->0 dead=1') dead, Partner $(n "$pl" 'aimshot result.*->0 dead=1'); Partner hits counted $(n "$hl" 'partner . hit original'), dropped $(n "$hl" 'DROPPED')"
echo "Host hurt $(n "$hl" 'Playtest: hurt')x, Partner hurt $(n "$pl" 'Playtest: hurt')x, enemies on the Partner $(n "$pl" 'targets partner')x"
