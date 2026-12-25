#!/bin/bash
# RUNNER does aim-walk, crouch-walk, stairs-free jump, melee, shots; summary of the watcher's view
G=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}; R=$(cd "$(dirname "$0")" && pwd)/rig.sh; RUN=$1
wl=$([ $RUN = MissionHost ] && echo partner || echo host); L=$G/raw/$wl-plugin.log
seg(){ n=$(wc -l < $L); lab=$1; shift; "$@"; sleep 1; tail -n +$n $L | grep Motion | python3 -c "
import sys,re
o=[float(re.search(r'off=([\d.]+)',l)[1]) for l in sys.stdin]
print('%-12s n=%d mean-off %.2f max-off %.2f'%('$lab',len(o),sum(o)/max(1,len(o)),max(o or [0])))"; tail -n +$n $L | grep AnimAudit | cut -c16-; }
aimwalk(){ $R key $RUN mousedown 3; $R hold $RUN 2 w; $R hold $RUN 1.5 a; $R key $RUN mouseup 3; }
crouch(){ $R hold $RUN 0.3 ctrl; $R hold $RUN 2 s; $R hold $RUN 0.3 ctrl; }
jump(){ $R key $RUN keydown w; sleep .5; $R hold $RUN 0.2 space; sleep 1.2; $R key $RUN keyup w; }
shoot(){ $R fire $RUN 4; }
walk(){ $R hold $RUN 2 d; $R hold $RUN 2 s; }
seg walk walk; seg aim-walk aimwalk; seg crouch crouch; seg jump jump; seg shoot shoot
