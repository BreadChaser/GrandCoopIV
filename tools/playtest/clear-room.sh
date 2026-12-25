#!/usr/bin/env bash
# Indoors: both players go up to the living enemies of a model one after another and shoot them; the Host is protected.
# The models of everybody in the room are in the RoomPeople lines of the host log. Stops when a scene or result comes.
# Usage: clear-room.sh SECONDS MODEL_REGEX [FRIEND_MODEL]   (e.g. 60 '(75CF09B4|0E28247F)' 58A1E271)
cd "$(dirname "$0")"; R=./rig.sh; root="${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}"; H=$root/raw/host-plugin.log; P=$root/raw/partner-plugin.log; end=$((SECONDS+$1)); h0=$(wc -l < $H); p0=$(wc -l < $P); heal=0; k=0
pid=$(pgrep -f "MissionHost.game.GTAIV.exe" | head -1)
over() { grep -E "MissionResult|Mission camera: broad|no jump while" <(tail -n +$h0 $H); } # hands off at once: a jump hangs the scene
while (( SECONDS < end )); do
  over && break
  if (( SECONDS >= heal )); then heal=$((SECONDS+25)); bash $R hold MissionHost 0.25 ctrl+F5 >/dev/null; bash $R hold MissionPartner 0.25 ctrl+F5 >/dev/null; fi
  t=$(grep RoomPeople $H | tail -1 | cut -c1-14); list=$(grep -F "$t" $H | grep -E "RoomPeople.* S model $2"); c=$(grep -c . <<<"$list"); [ -z "$list" ] && { echo "nobody near"; break; }
  k=$((k+1))
  # with a friend: the enemy next to him first, whoever runs ahead of him upsets the mission
  if [ -n "$3" ]; then
    list=$(awk -v f="$3" '{for(i=1;i<=NF;i++) if($i=="at"){x=$(i+1);y=$(i+2)}} index($0,"model " f){fx=x;fy=y} {l[NR]=$0;X[NR]=x;Y[NR]=y} END{for(i=1;i<=NR;i++) printf "%.1f\t%s\n",(X[i]-fx)^2+(Y[i]-fy)^2,l[i]}' <(grep -F "$t" $H | grep RoomPeople) | sort -n | cut -f2- | grep -E " S model $2" | head -2); c=$(grep -c . <<<"$list")
  fi
  line=$(sed -n "$(( (k-1) % c + 1 ))p" <<<"$list"); read x y z < <(sed -E 's/.* at (-?[0-9.]+) (-?[0-9.]+) (-?[0-9.]+) .*/\1 \2 \3/' <<<"$line")
  s=$(python3 -c "print('%.1f %.1f %.1f'%($x+[-2.2,2.2,0,0][$k%4],$y+[0,0,-2.4,2.4][$k%4],$z))"); nsenter -t $pid --user --mount --preserve-credentials sh -c 'echo "$2" > "$1"' _ $root/MissionHost/game/plugins/playtest-goto.txt "$s"
  over && break
  bash $R hold MissionHost 0.4 ctrl+F1 >/dev/null; sleep 1.5; bash $R hold MissionPartner 0.3 F11 >/dev/null; sleep 2.5
  for i in 1 2; do over >/dev/null && break; bash $R hold MissionPartner 0.6 ctrl+F4 >/dev/null & bash $R hold MissionHost 0.6 ctrl+F4 >/dev/null; wait; sleep 2; done
done
hl=$(tail -n +$h0 $H); pl=$(tail -n +$p0 $P)
echo "Host $(grep -c 'aimshot result.*dead=1' <<<"$hl") dead, Partner $(grep -c 'aimshot result.*dead=1' <<<"$pl"), hits $(grep -cE 'partner . hit original' <<<"$hl"), dropped $(grep -c DROPPED <<<"$hl"), Partner hurt $(grep -c 'Playtest: hurt' <<<"$pl"), on the Partner $(grep -c 'targets partner' <<<"$pl")"
