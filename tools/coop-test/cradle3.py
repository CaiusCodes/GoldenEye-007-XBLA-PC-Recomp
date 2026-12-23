# cradle3.py: console destroyed, then Trevelyan's escape driven with test hits from the nearest pad at his height;
# his state logged every 0.5 s (both PCs) to see where and how he stops
import sys,time,math; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from objlib import *; from natlib import *
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
t0=time.time()
while time.time()-t0<150 and not (h.u32(0x82F1F920)==4 and g.u32(0x82F1F920)==4): time.sleep(0.5)
time.sleep(2)
CONT=len(sys.argv)>5
if not CONT: g.send('CVAR=ge_coop_test_list_tags=8'); time.sleep(2)
if not CONT: print(P.shoot(1, 0, (1175,100,-312), [p[1] for p in pads_near(g,1175,-312,80,500,y=100,dy=150)][:3]))
T0=time.time()
def st():
    t=find_body(h,8)
    if not t: return 'gone'
    c=t[1]; m=h.u32(c+0x1C); tg=find_body(g,8)
    return '%5.1f act %2d pos %s frame %6.2f dmg %4.1f off %04X list %08X hid %04X pf %02X | guest copy %s | flags %08X cam %d/%d'%(time.time()-T0,
        t[3],[round(v) for v in t[2]],h.f32(m+0x28),h.f32(c+0xFC),h.u32(c+0x108)>>16,h.u32(c+0x104),h.u32(c+0x10)&0xFFFF,h.u8(t[0]+1),
        [round(v) for v in tg[2]] if tg else None,h.u32(STAGE_FLAGS),h.u32(0x82F1F920),g.u32(0x82F1F920))
def near_pad(p):
    for dy in (120,250,400):
        l=[q for q in pads_near(g,p[0],p[2],40,700,y=p[1],dy=dy)]
        if l: return l[0][1]
    return None
last=None; frozen=0
for rnd in range(30):
    t=find_body(h,8)
    if not t: print('trev gone'); break
    pad=near_pad(t[2])
    if pad is not None: warp(g,pad,face=(t[2][0],t[2][2]))
    time.sleep(1)
    g.send('CVAR=ge_coop_test_hit=4')
    for k in range(10):
        time.sleep(0.5); s=st(); print(' ', 'pad', pad, s, flush=True)
        if h.u32(0x82F1F920)!=4 or (find_body(h,8) or [0,0,0,4])[3]==4: break
    t2=find_body(h,8)
    if t2 and last and d2(t2[2],last)<1: frozen+=1
    else: frozen=0
    last=t2[2] if t2 else None
    if rnd%3==0: P.shot('r%d'%rnd)
    if frozen>=6 or h.u32(0x82F1F920)!=4 or not find_body(h,8) or find_body(h,8)[3]==4: break
print('end of the drive:', st())
h.send('CVAR=ge_coop_test_list_tags=120'); g.send('CVAR=ge_coop_test_list_tags=120'); time.sleep(1)
for i in range(8):
    time.sleep(1)
    h.send('CVAR=ge_coop_test_list_tags=120'); g.send('CVAR=ge_coop_test_list_tags=120')
    if i in (1,4,7): P.shot('o%d'%i)
P.report('stop')
