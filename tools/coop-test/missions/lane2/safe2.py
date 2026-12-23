# safe2.py <T> <M> <R> <tag> [guest host ...]: one Bond at a time at Archives' safe, picture right after A
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g; T=tags(P,20); d=T[3]['obj']; X,Y,Z=T[3]['pos']
print(inv(P),'lock',hex(h.u32(d+0x9C)))
for n in (sys.argv[5:] or ['guest','host']):
    x,i,o,oi=(g,1,h,0) if n=='guest' else (h,0,g,1)
    warp(o,150); warp(x,73,face=(X,Z)); look_at(x,i,(X,Y+20,Z)); time.sleep(.5); x.send('A'); time.sleep(.7); P.shot('sf_'+n); time.sleep(1.5)
    print(n,'pressed A at',[round(v) for v in bpos(x,i)],'door host',doorst(h,d),'guest',doorst(g,d),flush=True)
