# exitback.py <T> <M> <R> <tag>: Bunker 2: the host stands by the exit (pad 50), the guest dies beside him, comes back; does the exit script count him? twice
import sys,time,math; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
from objlib import pad_pos
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g; ready(P)
room=lambda x,i:'%02X'%x.read(x.u32(x.u32(player(x,i)+428)+24),4)[3]
print('exit room %02X'%pad_room(g,51),{k:([round(v) for v in pad_pos(g,k)],'%02X'%pad_room(g,k)) for k in (50,51,118,119)})
for n in (1,2):
    warp(h,50,face=(0,-4187)); warp(g,50,face=(0,-4187)); go(h,0,0,-2383-150*n,40,6); t=time.time()
    while time.time()-t<20 and max(math.dist(bpos(h,i),bpos(g,i)) for i in (0,1))>60: time.sleep(.2)
    print(n,'host',[round(v) for v in bpos(h,0)],'room',room(h,0),'guest',[round(v) for v in bpos(g,1)],'room',room(g,1),'camera',h.u32(0x82F1F920),g.u32(0x82F1F920),flush=True)
    mark_respawns(P); print('  respawn after',die_and_respawn(P,g,1,25))
    for k in range(6): print('   guest',[round(v) for v in bpos(g,1)],'room',room(g,1),'from host',round(math.dist(bpos(g,1),bpos(g,0))),'camera',h.u32(0x82F1F920),g.u32(0x82F1F920),'state',h.u32(0x830878DC),flush=True); time.sleep(1)
    P.shot('eb%d'%n)
for c in ('COOPA','COOPB'): print(c,[P.log_lines(c,w,3) for w in ('is back in room','counts for room','step from','respawns beside','respawns at')])
print(status(P)); crashes(P)
