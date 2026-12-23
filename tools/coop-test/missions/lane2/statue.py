# statue.py <tools> <M> <R> <tag> [steps...]: Statue (22) on 00 Agent, start to end
# NET_STAGE=22 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
# steps: look val trev heli nat rec exit      Shortcuts: warps between places.
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
from objlib import pad_pos
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
steps=sys.argv[5:] or 'look val trev heli nat rec exit'.split()
ready(P); T=tags(P,10)
FL=lambda x: x.u32(0x83062BC4)
def who(x,body=None): return [(chrnum(x,c[1]),x.u8(c[1]+15),c[3],[round(v) for v in c[2]]) for c in chrs(x) if body is None or x.u8(c[1]+15)==body]
def near_pad(X,Z,rmin=60,rmax=900): return [r[1] for r in pads_near(g,X,Z,rmin,rmax)]
def texts(name): 
    for c in ('COOPA','COOPB'):
        pass
def follow(secs,stop,say=5):
    t0=time.time(); last=0
    while time.time()-t0<secs:
        f=FL(h),FL(g)
        if stop(f[0]): break
        if time.time()-last>say: last=time.time(); print('   %3.0f s flags host %08X guest %08X'%(time.time()-t0,*f),'status',status(P),'guest',[round(v) for v in bpos(g,1)],flush=True)
        time.sleep(.5)
    return time.time()-t0
if 'look' in steps:
    for x in (h,g): print('chrs',who(x)); print('tags',{k:(v['type'],v['pos']) for k,v in T.items()})
    print('pads',{k:[round(v) for v in pad_pos(g,k)] for k in (1,2,6,9,10,12,22,24,50,54,59,139)}); print(inv(P)); step(P,'start')
if 'hostval' in steps:              # the host meets Valentin
    warp(h,8,face=(-4640,4860)); time.sleep(.5); print('host at Valentin'); t=follow(60,lambda f:f&0x100); print('Valentin done after %.0f s'%t); step(P,'hostval')
if 'shoottrev' in steps:            # failure: the guest comes armed and shoots at Trevelyan
    a=pad_pos(g,59); print('gun',hold(g,1,4,'Y')); warp(g,5,face=(a[0],a[2])); print(go(g,1,a[0],a[2],120,15)); t=follow(20,lambda f:f&0x40000); time.sleep(2)
    for n in range(6):
        tv=who(h,8)
        if not tv or FL(h)&0x200000: break
        c=tv[0][3]; look_at(g,1,(c[0],c[1]+40,c[2])); g.send('FIRE=3'); time.sleep(1); print('  shot',n,'Trevelyan',tv,'flags %08X %08X'%(FL(h),FL(g)))
    P.shot('trevshot'); time.sleep(3); step(P,'shoottrev'); 
if 'val' in steps:
    v=by_num(h,1); X,Y,Z=v[2]; print('Valentin',[round(q) for q in v[2]])
    warp(g,8,face=(X-200,Z)); go(g,1,X+90,Z,30,4); print('guest',[round(q) for q in bpos(g,1)])      # Valentin stands inside a container
    look_at(g,1,(X,Y+60,Z)); P.shot('val0'); shots=iter(range(1,9)); 
    t=follow(60,lambda f:f&0x100); time.sleep(.3); P.shot('val1'); print('Valentin done after %.0f s'%t); step(P,'val')
if 'trev' in steps:                 # Trevelyan at the statue: unarmed, no shots
    print('fists guest',hold(g,1,1,'Y')); a=pad_pos(g,59); ks=pads_near(g,a[0],a[2],150,3000); print([(r[1],round(r[0]),round(r[3])) for r in ks[:6]])
    warp(g,ks[0][1],face=(a[0],a[2])); print(go(g,1,a[0],a[2],120,15)); P.shot('trev0')
    t=follow(20,lambda f:f&0x40000); print('Trevelyan there after %.0f s'%t,who(h,8),who(g,8)); 
    tv=who(h,8)
    if tv: look_at(g,1,(tv[0][3][0],bpos(g,1)[1],tv[0][3][2]))
    time.sleep(4); P.shot('trev1'); t=follow(70,lambda f:f&0x8000); P.shot('trev2'); print('his talk ended after %.0f s'%t,'weapon',weapon(g,1),weapon(h,0)); step(P,'trev')
    t=follow(20,lambda f:f&0x08000000); print('helicopter moved, countdown after %.0f s'%t); step(P,'heli')
    print('Natalya host',who(h,16),'guest',who(g,16)); T2=tags(P,10); print('helicopter host',T2[0]['pos'],'recorder',T2[1]['pos'],[[round(x.f32(T2[k]['prop']+12+4*j)) for j in range(3)] for x in (h,g) for k in (0,1)])
if 'nat' in steps:                  # free Natalya by the helicopter before the blast
    n=who(h,16); print('Natalya',n); X,Y,Z=n[0][3]
    ks=pads_near(g,X,Z,250,2500); print([(r[1],round(r[0]),round(r[3])) for r in ks[:6]])
    for r in ks[:4]:
        warp(g,r[1],face=(X,Z)); q=go(g,1,X,Z,60,12); print('pad',r[1],q)
        if q[0]: break
    look_at(g,1,(X,bpos(g,1)[1]-40,Z)); P.shot('nat0'); t=follow(20,lambda f:f&0x20000000,3); print('freed after %.0f s'%t); P.shot('nat1')
    away=[r for r in pads_near(g,X,Z,1200,3500)][0]; warp(g,away[1],face=(X,Z)); print('guest away at',away[1]); look_at(g,1,(-16231,1045,4804))
    for k in range(3): time.sleep(1.5); print('  Natalya',who(h,16),who(g,16))
    t=follow(200,lambda f:f&0x40000000,10); P.shot('blast'); time.sleep(3); step(P,'nat')
    rec=[[round(x.f32(T[1]['prop']+12+4*j)) for j in range(3)] for x in (h,g)]; print('RECORDER host',rec[0],'guest',rec[1],'same' if rec[0]==rec[1] else 'DIFFERENT'); print('heli',both_destroyed(P,T[0]['obj']))
recpos=lambda: [[round(x.f32(T[1]['prop']+12+4*j)) for j in range(3)] for x in (h,g)]
if 'rec' in steps:
    print('recorder',recpos(),'Natalya',who(h,16)); X,Y,Z=recpos()[1]
    for i in range(3):
        k=pads_near(g,X,Z,0,2500)[i]; warp(g,k[1],face=(X,Z)); q=go(g,1,X,Z,20,20); time.sleep(1); print(k[1],q,inv(P)[1][1])
        if '%08X'%T[1]['prop'] in str(inv(P)[1]): break
    look_at(g,1,(X,0,Z)); step(P,'rec'); print('recorder now',recpos(),'state',['%02X'%x.u8(T[1]['obj']+2) for x in (h,g)],'prop parent/flags',[x.read(T[1]['prop'],2).hex() for x in (h,g)],[any(r[0]==T[1]['prop'] for r in props(x,(3,))) for x in (h,g)])
    for k in range(4): time.sleep(2); print('  Natalya',who(h,16),who(g,16),'flags %08X %08X'%(FL(h),FL(g)))
if 'our' in steps:                  # Ourumov and his men at the car park, holding Natalya: listen, don't shoot
    warp(h,8); print('waiting for Mishkin (nobody near the car park): %.0f s'%follow(30,lambda f:f&0x02000000)); time.sleep(3)
    print('Mishkin host',who(h,19)[:1],'guest',who(g,19)[:1],'fists',hold(g,1,1,'Y')); o=[c for c in who(h,19) if c[0]==10]
    if o:
        X,Y,Z=o[0][3]; k=pads_near(g,X,Z,700,2500)[0]; warp(g,k[1],face=(X,Z)); print(k[1],go(g,1,X,Z,650,10)); look_at(g,1,(X,Y+50,Z)); P.shot('our0'); time.sleep(7); P.shot('our1'); step(P,'our')
if 'exit' in steps:
    r=pad_room(g,22); print('exit room %02X'%r,'pads in it',[q[1] for q in pads_near(g,*[pad_pos(g,22)[k] for k in (0,2)],0,9000) if pad_room(g,q[1])==r]); warp(g,227) if pad_room(g,227)==r else warp(g,226); watch_end(P)
if 'death' in steps:
    both_up(P); print('guest dies',die_and_respawn(P,g,1),inv(P)); step(P,'death')
crashes(P)
