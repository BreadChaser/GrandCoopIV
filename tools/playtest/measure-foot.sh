#!/bin/bash
# Host start/stop/turn legs; summary of the Partner's view of it
L=$1
G=${GCIV_RIG:-/home/tony/.cache/agent-scratch/grand-coop-iv/rig}; R=$(cd "$(dirname "$0")" && pwd)/rig.sh
for r in "Host 1332 60 31" "Partner 1335 64 31"; do set -- $r; echo "$2 $3 $4" > $G/runtime/upper/Mission$1/plugins/playtest-goto.txt; done
($R hold MissionHost 0.5 ctrl+F1 & $R hold MissionPartner 0.5 ctrl+F1 & wait); sleep 3
n=$(wc -l < $G/raw/partner-plugin.log)
for k in s w a d s w; do $R key MissionHost keydown $k; $R hold MissionHost 2.2 space; $R key MissionHost keyup $k; sleep 1.6; done
tail -n +$n $G/raw/partner-plugin.log | grep Motion > $G/raw/motion-$L.txt
python3 - $G/raw/motion-$L.txt <<'P'
import re,sys
rows=[]
for l in open(sys.argv[1]):
    m=re.match(r'\[(\d+):(\d+):([\d.]+)\] Motion: id=\d+ real=([\d.]+) copy=([\d.]+) off=([\d.]+)',l)
    if m: rows.append((int(m[1])*3600+int(m[2])*60+float(m[3]),float(m[4]),float(m[5]),float(m[6])))
legs=[];cur=[]
for r in rows:
    if cur and r[0]-cur[-1][0]>.6: legs.append(cur);cur=[]
    cur.append(r)
if cur: legs.append(cur)
for g in legs:
    if len(g)<8: continue
    a=next((r[0] for r in g if r[1]>3),None); b=next((r[0] for r in g if r[2]>3),None)
    e=[r[0] for r in g if r[1]>1]; f=[r[0] for r in g if r[2]>1]
    print('leg %.1fs start-lag %s stop-lag %.2f max-off %.2f mean-off %.2f'%(g[-1][0]-g[0][0],'%.2f'%(b-a) if a and b else None,(f[-1]-e[-1]) if e and f else 9,max(r[3] for r in g),sum(r[3] for r in g)/len(g)))
P
