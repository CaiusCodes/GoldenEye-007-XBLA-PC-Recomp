# stend.py <tools> <M> <R> <tag> : Statue's ending the short way: flags set by hand on the host, recorder picked up, Mishkin spawned, the guest walks out
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
from poke import Poker
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
ready(P); T=tags(P,10); f=lambda:'%08X %08X'%(h.u32(0x83062BC4),g.u32(0x83062BC4))
warp(h,4); Poker(h).w32(0x83062BC4,h.u32(0x83062BC4)|0x01800F00); time.sleep(2); print(f(),status(P))
print('recorder',pick_up(P,g,1,T[1]['prop']),status(P)); time.sleep(4); print(f(),[(chrnum(x,c[1]),[round(v) for v in c[2]]) for x in (h,g) for c in chrs(x) if x.u8(c[1]+15)==19])
import struct
def off10(x,i):
    p=player(x,i); b=bpos(x,i); d=x.read(p,0x3000); f=lambda o:struct.unpack('>f',d[o:o+4])[0]
    return [o for o in range(0,0x2ff0,4) if all(abs(f(o+4*k)-10*b[k])<60 for k in (0,1,2)) and abs(b[0])>100]
def near1(x,i,tol=30):
    p=player(x,i); b=bpos(x,i); d=x.read(p,0x3000); f=lambda o:struct.unpack('>f',d[o:o+4])[0]
    return [o for o in range(0,0x2ff0,4) if all(abs(f(o+4*k)-b[k])<tol for k in (0,2))]
OF=off10(g,1); print('offsets of 10x the position',OF,off10(h,0),'1x',near1(g,1)); N1=near1(g,1)
trip=lambda x,i,o:[round(x.f32(player(x,i)+o+4*k)) for k in range(3)]
who=sys.argv[5] if len(sys.argv)>5 else 'guest'
def snap(x,i):
    o=[('P%d'%k,[round(v) for v in bpos(x,k)]) for k in (0,1)]
    o+=[('body%d'%chrnum(x,c[1]),x.u8(c[1]+15),[round(v) for v in c[2]],'fl %02X'%x.u8(c[0]+1)) for c in chrs(x) if chrnum(x,c[1])<13 or x.u8(c[1]+15) not in (19,3,4,16,8,10)]
    return o
warp(*((g,227) if who=='guest' else (h,227))); t0=time.time(); n=0
import threading; tr={0:[],1:[]}
def sample(x,i):
    p=player(x,i); pr=x.u32(p+428); c=x.u32(pr+8); last=None
    while time.time()-t0<9:
        if x.u32(0x82F1F920)!=7: time.sleep(.002); continue
        r=(x.u8(pr+1),hex(x.u32(c+0x14)),trip(x,i,1500),trip(x,i,1260),[round(v) for v in bpos(x,i)],trip(x,i,336))
        if r!=last: tr[i].append((round(time.time()-t0,3),)+r); last=r
        time.sleep(.004)
th=[threading.Thread(target=sample,args=a) for a in ((h,0),(g,1))]
print('pad 227',[round(v) for v in pad_pos(g,227)],'pad 16',[round(v) for v in pad_pos(g,16)],'Bonds',[round(v) for v in bpos(h,0)],[round(v) for v in bpos(g,1)])
[q.start() for q in th]
while time.time()-t0<15:
    c=(h.u32(0x82F1F920),g.u32(0x82F1F920))
    if c==(7,7) and n<3 and time.time()-t0>1.5+n*1.7:
        print('%.1f'%(time.time()-t0)); print(' host  body',[round(v) for v in bpos(h,0)],'look target',[trip(h,0,o+12) for o in OF],{o:trip(h,0,o) for o in N1}); print(' guest body',[round(v) for v in bpos(g,1)],'look target',[trip(g,1,o+12) for o in OF],{o:trip(g,1,o) for o in N1}); P.shot('se%d'%n); n+=1
    if h.u32(0x8272B35C) in (13,14): break
    time.sleep(.1)
[q.join() for q in th]
for i in (0,1):
    print('--',('host','guest')[i],'time, prop flags, chr flags, eye pos (1500), look target (1260), body, camera')
    for r in tr[i][:14]+tr[i][14:90:12]: print('  ',*r)
print(status(P)); crashes(P)
