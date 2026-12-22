#!/usr/bin/env bash
# Do enemies hurt the Partner, and does the Host see his health? Free roam, both on foot. Three armed
# enemies are spawned round the Host; the Partner stands beside him, does not shoot and gets no protection.
# Prints who was hurt. Usage: test-enemy-fire.sh X Y Z
set -euo pipefail
R="$(cd "$(dirname "$0")" && pwd)/rig.sh"; root="${GCIV_RIG:-/tmp/gciv-rig}"
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1) || { echo "the rig is not running"; exit 1; }
nsenter -t "$pid" --user --mount --preserve-credentials sh -c 'echo "$1" > "$2"' _ "$1 $2 $3" "$root/MissionHost/game/plugins/playtest-goto.txt"
bash "$R" hold MissionHost 0.4 ctrl+F1; sleep 3
bash "$R" hold MissionPartner 0.5 F11; sleep 4
bash "$R" hold MissionHost 0.5 ctrl+F5; bash "$R" hold MissionPartner 0.5 ctrl+F5; sleep 6
bash "$R" hold MissionPartner 4 w # out of the Host's shadow, nearer to some of the enemies
h=$(wc -l < "$root/raw/host-plugin.log"); p=$(wc -l < "$root/raw/partner-plugin.log")
bash "$R" hold MissionHost 0.4 ctrl+F7; sleep 3
# The Partner does nothing: enemies must pick him by themselves when he is the nearer one.
for i in 1 2 3; do sleep 5; bash "$R" look "fire$i" >/dev/null; done
bash "$R" hold MissionHost 0.4 ctrl+F8
echo "== host";    tail -n +"$h" "$root/raw/host-plugin.log" | grep -iE "Playtest: hurt|arena spawned" | cut -c1-170 | tail -25
echo "== partner"; tail -n +"$p" "$root/raw/partner-plugin.log" | grep -iE "Playtest: hurt|targets partner|shooting, flags" | cut -c1-170 | tail -25
