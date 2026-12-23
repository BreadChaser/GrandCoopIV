#!/usr/bin/env python3
"""only-on-one.py [METRES]: people and cars near the Host that exist in one of the two games only (1.2.0.59 only).
Passers-by come and go; mission people (by 2) and cars that stay on the list are worth a look."""
import math, sys

from ivmem import PEDS, Game

R=float(sys.argv[1]) if len(sys.argv)>1 else 40
def peds(g):
    st,fl,n,sz=g.read('IIii',g.read('I',PEDS)[0]); f=g.read(f'{n}B',fl); o=[]
    for i in range(n):
        if f[i]&0x80: continue
        a=st+i*sz; m=g.read('I',a+0x20)[0]
        if m: o.append((g.read('3f',m+0x30),g.read('H',a+0x2e)[0],g.read('f',a+0x1f0)[0],i<<8|f[i],g.read('B',a+0xa60)[0]))
    return o
H,P=peds(Game("MissionHost")),peds(Game("MissionPartner")); me=next(p for p in H if p[3]>>8==0)
for name,A,B in (('only on Host',H,P),('only on Partner',P,H)):
    for p in A:
        d=math.dist(p[0],me[0])
        if d<R:
            q=min(B,key=lambda b:math.dist(b[0],p[0])+(0 if b[1]==p[1] else 50)); e=math.dist(q[0],p[0])
            if e>2.5 or q[1]!=p[1]: print(name,p[3],'idx',p[1],'hp %.0f'%p[2],'by',p[4],[round(x,1) for x in p[0]],'%.0f m away; nearest same %.1f m'%(d,e))
print(len(H),len(P))

for name, a, b in (("only on Host", Game("MissionHost"), Game("MissionPartner")), ("only on Partner", Game("MissionPartner"), Game("MissionHost"))):
    there = list(b.cars())
    for _, pos in a.cars():
        d = math.dist(pos, me[0])
        if d < R and min((math.dist(p, pos) for _, p in there), default=999) > 4: print(name, "car", [round(x, 1) for x in pos], "%.0f m away" % d)
