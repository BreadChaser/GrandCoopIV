#!/usr/bin/env bash
# Starts story missions by their script, without playing up to them: opening scene on both clients, then both
# screens and who exists on one of them only. About 3.5 minutes each. The story state is that of the save, so a
# mission can misbehave here that is fine in the real story: judge the difference between the screens.
# Usage: try-missions.sh SAVE NAME...   (e.g. manny1 packie1)
# PARTNER_AT="x y z": the Partner waits there, as at the contact's door; else he is far from the scene.
set -u  # no pipefail: grep -q ends the tail before it
here="$(cd "$(dirname "$0")" && pwd)"; R="$here/rig.sh"; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; H=$root/raw/host-plugin.log; P=$root/raw/partner-plugin.log
save=$1; shift; h() { bash "$R" hold MissionHost "$@" >/dev/null; }
put() { nsenter -t "$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1)" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1" "$root/MissionHost/game/plugins/$2"; }
# One start (one Rockstar sign-in) for all missions; between them the save is loaded again.
bash "$R" again "$save" > /home/tony/.cache/agent-scratch/grand-coop-iv/rig/raw/again.txt 2>&1 || { echo "the games did not come up"; exit 1; }
hn=0; pn=0; hl() { tail -n +$((hn + 1)) "$H"; }; pl() { tail -n +$((pn + 1)) "$P"; }
first=1
for name in "$@"; do
  echo "=== $name"
  if [ $first = 0 ]; then
    [ "$(pgrep -fc "Mission(Host|Partner).game.GTAIV.exe -skip")" -ge 2 ] || { echo "a game is gone"; exit 1; }
    bash "$R" load
  fi
  first=0; sleep 5; hn=$(wc -l < "$H"); pn=$(wc -l < "$P")
  if [ -n "${PARTNER_AT:-}" ]; then
    nsenter -t "$(pgrep -f "MissionPartner.game.GTAIV.exe" | head -1)" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$PARTNER_AT" "$root/MissionPartner/game/plugins/playtest-goto.txt"
    bash "$R" hold MissionPartner 0.4 ctrl+F1 >/dev/null; sleep 12
  fi
  # Beside the gun shop: its script waits there, and the mission starts inside such a wait.
  put "$name" playtest-script.txt; h 0.6 ctrl+F2; sleep 3; put "1040 5 31" playtest-goto.txt; h 0.4 ctrl+F1; sleep 14
  hl | grep -q "started script $name" || { echo "not started: $(hl | grep -oE "Playtest: .*(script|$name).*" | tail -1)"; continue; }
  for _ in $(seq 20); do hl | grep -q "Host cutscene started" && break; sleep 1.5; done
  if ! hl | grep -q "Host cutscene started"; then h 0.4 ctrl+F12; sleep 14; fi
  if hl | grep -q "Host cutscene started"; then
    sleep 11; bash "$R" look "$name-scene" >/dev/null
    for _ in 1 2 3 4 5 6 7 8; do bash "$R" key MissionHost key space; sleep 2.5; hl | grep "Host cutscene" | tail -1 | grep -q ended && break; done; sleep 2
    for _ in 1 2 3 4; do bash "$R" key MissionPartner key space; sleep 3; pl | grep -q "teardown & regroup" && break; done; sleep 9
    (hl; pl) | grep -oE "(Host cutscene (started|ended) '[^']*'|Partner cutscene '[^']*' PLAYING|teardown & regroup complete)" | paste -sd'|'
  else echo "no opening scene"; fi
  bash "$R" look "$name" >/dev/null; python3 "$here/only-on-one.py" 45
  (hl; pl) | grep -E "CRASH:|recovered fault|MissionResult|MissionEnd: now" | cut -c1-140 | tail -4
done
