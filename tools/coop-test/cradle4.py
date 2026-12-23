# cradle4.py T M R name: go on from cradle3.py: the guest goes to pads in Trevelyan's view, all round him, and hits him until the ending
import sys,time,math; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from objlib import *; from natlib import *
P=Pair(sys.argv[2], None, sys.argv[4]); h,g=P.h,P.g
T0=time.time()
def st():
    t=find_body(h,8)
    return '%5.1f trev %s | guest at %s | flags %08X | cam %s/%s match %s/%s'%(time.time()-T0,('act %d at %s dmg %.1f'%(t[3],[round(v) for v in t[2]],h.f32(t[1]+0xFC))) if t else 'gone',
        ([round(v) for v in bpos(g,1)] if g.u32(0x82F1FA98+4) else None),h.u32(STAGE_FLAGS),h.u32(0x82F1F920),g.u32(0x82F1F920),h.u32(0x830878DC),g.u32(0x830878DC))
print(st(),flush=True)
used={}
for rnd in range(150):
    if h.u32(0x82F1F920)!=4 or h.stage()==90 or not find_body(h,8): break
    t=find_body(h,8); p=(t[2][0],h.f32(t[1]+0xA8)+110,t[2][2])
    pads=[]
    for dy in (130,250,400):
        pads=[q for q in pads_near(g,p[0],p[2],30,900,y=p[1],dy=dy)]
        if len(pads)>=3: break
    pads.sort(key=lambda q:(used.get(q[1],0),q[0]))
    if pads:
        pad=pads[0][1]; used[pad]=used.get(pad,0)+1; warp(g,pad,face=(p[0],p[2])); time.sleep(.6)
    g.send('CVAR=ge_coop_test_hit=6'); time.sleep(2.2)
    if rnd%3==0: print(rnd,pads[0][1] if pads else None,st(),flush=True)
print('after:',st())
for i in range(40):
    if i%5==0: print('  ',st(),flush=True)
    if h.u32(0x8272B35C) in (13,14) and g.u32(0x8272B35C) in (13,14): break
    time.sleep(1.5)
P.report('end'); print('menus',h.menu(),g.menu())
