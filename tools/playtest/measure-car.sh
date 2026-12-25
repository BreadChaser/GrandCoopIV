#!/bin/bash
# drive.sh DRIVER : the driver (already seated) does launch, turn, brake, reverse, handbrake; other screen's view
G=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}; R=$(cd "$(dirname "$0")" && pwd)/rig.sh; D=$1
wl=$([ $D = MissionHost ] && echo partner || echo host); L=$G/raw/$wl-plugin.log; dl=$([ $D = MissionHost ] && echo host || echo partner); M=$G/raw/$dl-plugin.log
seg(){ n=$(wc -l < $L); m=$(wc -l < $M); lab=$1; shift; "$@"; tail -n +$((n+1)) $L | grep CarMotion | python3 -c "
import sys,re
r=[[float(x) for x in re.findall(r'(?:real|copy|off|late|dz|turn|slide|wheels)=(-?[\d.]+)',l)] for l in sys.stdin]
n=len(r) or 1
c=lambda i:[x[i] for x in r] or [0]
print('%-10s n=%3d top %.0f m/s off mean %.2f max %.2f | behind mean %.2f max %.2f | turn max %.0f | dz %.2f..%.2f | slide %d%% offwheels %d%%'%('$lab',len(r),max(c(0)),sum(c(2))/n,max(c(2)),sum(c(3))/n,max(c(3)),max(c(5)),min(c(4)),max(c(4)),100*sum(c(6))/n,100-100*sum(c(7))/n),end=' ')"; tail -n +$((m+1)) $M | grep MyCar | awk '{n++; if(/wheels=0/)o++} END{printf "(real car off wheels %d%%)\n", n?100*o/n:0}'; }
m0=$(wc -l < $M); $R hold $D 1.2 w; sleep .8; [ $(tail -n +$((m0+1)) $M | grep -c MyCar) -gt 1 ] || { echo "driver is not in a moving car"; exit 1; }
combo(){ a=$1; b=$2; t=$3; $R key $D keydown $a; $R key $D keydown $b; sleep $t; $R key $D keyup $b; $R key $D keyup $a; }
stop(){ sleep 2.5; }
seg launch $R hold $D 2.5 w; seg turn combo w a 2; seg brake $R hold $D 1.5 s; seg reverse $R hold $D 2 s; seg rev-turn combo s d 1.5; seg fwd $R hold $D 2 w; seg handbrake combo a space 1.5; seg rest stop
