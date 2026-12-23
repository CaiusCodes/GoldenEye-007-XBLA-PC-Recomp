# bunk2.py <tools> <M> <R> <tag> [steps...]: Bunker 2 (27) on 00 Agent, start to end
# NET_STAGE=27 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
# steps: key door g18 lists tape keys safe cams death nat exit  (run a few at a time: the whole takes ~10 min)
# Shortcuts: warps between rooms; bullets (ammo()) for the guard's AK47.
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
from objlib import pad_pos
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
steps=sys.argv[5:] or 'key door g18 lists tape keys safe cams death nat exit'.split()
ready(P); T=tags(P,40); CELL,NCELL=T[26]['obj'],T[3]['obj']
def has(i,prop): return '%08X'%prop in str(inv(P)[i].get(i,''))
def keyprop(bits):
    l=[r for r in carried(h) if r[4]==4 and r[5]=='%08x'%bits]; return l[0][2] if l else None
if 'key' in steps:
    print('magnet', hold(g,1,60,'B'), go(g,1,-3330,4720,25,20)); look_at(g,1,(-3288,167,4993)); g.send('FIRE=20'); time.sleep(3); print('key', inv(P)[1]); step(P,'key')
if 'door' in steps:
    print(go(g,1,-3400,4640,25,20), go(g,1,-3473,4715,25,20)); look_at(g,1,(-3473,167,4790)); g.send('A'); time.sleep(1.8)
    print('cell door host',doorst(h,CELL),'guest',doorst(g,CELL)); step(P,'door')
if 'g18' in steps:
    k18=keyprop(2); print('fists',hold(g,1,1,'Y')); print(d2(bpos(g,1),(-3473,0,4900))>900 or go(g,1,-3473,4900,40,10)); print('guard 18',fight(P,g,1,18,80,fire='FIRE=3')); time.sleep(2.5)
    c=by_num(h,18); print(go(g,1,c[2][0],c[2][2],15,12)); print(k18 and not has(1,k18) and pick_up(P,g,1,k18)); print("Natalya's key",k18 and has(1,k18),inv(P)[1]); step(P,'g18')
if 'lists' in steps:
    ammo(g,1); print('gun',hold(g,1,8,'Y')); print('staff list guest', pick_up(P,g,1,T[1]['prop'])); step(P,'stafflist')
    print('guard 20',gun_kill(P,g,1,20)); print('casualty list host', pick_up(P,h,0,T[0]['prop'])); step(P,'lists')
if 'tape' in steps:
    print('tape (host)', pick_up(P,h,0,T[2]['prop'])); step(P,'tape')
if 'keys' in steps:
    for num,bits in ((11,0x10),(6,0x20)):
        kp=keyprop(bits); ammo(g,1); print('guard',num,gun_kill(P,g,1,num),'key guest',kp and pick_up(P,g,1,kp))
    print(inv(P)); step(P,'keys')
def at_safe(x,i,name):
    sd=[r for r in props(g,(1,)) if g.u32(r[2]+4)>>16==293][0]; X,Y,Z=sd[4]; both_up(P)
    for n in range(4):
        warp(x,12,face=(X,Z)); go(x,i,-890,4480,45,8); b=bpos(x,i); look_at(x,i,(-705,120,4473)); x.send('A'); time.sleep(.6); P.shot(name); time.sleep(1.4); r=doorst(h,sd[2]),doorst(g,sd[2])
        print(' %s: %s at %s (%.0f from it) presses A: safe door host %s guest %s'%((name,'host' if i==0 else 'guest',[round(v) for v in b],d2(b,(X,0,Z)))+r),flush=True)
        if r[0][0]>1 or (d2(b,(X,0,Z))<215 and n>0): break
if 'guards' in steps:
    ammo(g,1); hold(g,1,8,'Y'); [print('guard',n,gun_kill(P,g,1,n,25)) for n in (25,26) if by_num(h,n) and by_num(h,n)[3] not in (4,5)]
def get_key(x,i,kp,num):             # a guard's key by the door (-517,4803) or anywhere: guards near it first, then in from both sides, opening the door
    if not kp: return False
    if pick_up(P,x,i,kp): return True
    X,Z=x.f32(kp+12),x.f32(kp+20); print('  key at',round(X),round(Z))
    for n in [chrnum(h,c[1]) for c in chrs(h) if d2(c[2],(X,0,Z))<450 and c[3] not in (4,5)][:4]: print('  guard',n,gun_kill(P,x,i,n,20))
    for k in (12,80):
        warp(x,k,face=(X,Z)); look_at(x,i,(X,bpos(x,i)[1],Z)); k==80 and (x.send('A'),time.sleep(2)); r=[go(x,i,a,b,30,10) for a,b in (((-700,4680),(-600,4740)) if k==12 else ((X+60,Z+50),))+((X,Z),)]; time.sleep(1); print('  from pad',k,r[-1])
        if has(i,kp): return True
    return False
if 'hsafe' in steps: print(inv(P)); warp(g,47); at_safe(h,0,'safe_host'); warp(h,102)
if 'getkey' in steps: print('key 0x10 guest',get_key(g,1,0x82F22E00,11))
if 'nokey' in steps: at_safe(g,1,'safe_nokey'); warp(g,47)
if 'split' in steps:      # guest has key 0x10, host 0x20: the HOST opens the safe
    kp=keyprop(0x10); ammo(g,1); print('guard 11',gun_kill(P,g,1,11),'key 0x10 guest',get_key(g,1,kp,11)); at_safe(h,0,'safe_10only'); warp(h,47)
    kp=keyprop(0x20); print('guard 6',gun_kill(P,g,1,6),'key 0x20 host',get_key(h,0,kp,6)); print(inv(P)); warp(g,47); at_safe(h,0,'safe_host'); warp(h,102)
if 'safe' in steps:
    ammo(g,1); both_up(P); sd=[r for r in props(g,(1,)) if g.u32(r[2]+4)>>16==293][0]; X,Y,Z=sd[4]
    for n in range(3):
        if doorst(g,sd[2])[0]>1: break
        warp(g,12,face=(X,Z)); print('guards shot',clear(P,g,1,700,25,keep=(16,)),go(g,1,-780,4640,25,8),go(g,1,-880,4500,20,12)); look_at(g,1,(-705,120,4473)); g.send('A'); time.sleep(2); print('safe door host',doorst(h,sd[2]),'guest',doorst(g,sd[2]))
        if doorst(g,sd[2])[1] or doorst(g,sd[2])[0]>1: break
    P.shot('safe')
    for n in range(4):
        warp(g,12,face=(X,Z)); clear(P,g,1,700,15,keep=(16,)); go(g,1,-780,4640,25,8)
        for wp in ((-880,4640),(-930,4540),(-930,4400),(-830,4440),(-790,4455)):
            r=go(g,1,*wp,25,10); look_at(g,1,T[34]['pos']); g.send('A'); time.sleep(.9)
            if has(1,T[34]['prop']): break
        if has(1,T[34]['prop']): break
        print('  not reached from',r)
    print('manual',has(1,T[34]['prop']),inv(P)); step(P,'manual')
def cam31():
    D=0x44702D20; t=T[31]
    warp(g,78,face=(-1387,2600))
    if doorst(g,D)[0]<0.5: g.send('A'); time.sleep(2)
    go(g,1,-1387,2190,15,10); hold(g,1,8,'Y')
    for up in (0,8,-8,16):
        look_at(g,1,(t['pos'][0],t['pos'][1]+up,t['pos'][2]+15)); g.send('FIRE=15'); time.sleep(.8)
        if destroyed(g,t['obj']): return 'shot from the shaft'
    return 'NOT destroyed'
if 'cams' in steps:
    print('gun', 'w8 ' in inv(P)[1][1][1] or get_gun(P,g,1)); ammo(g,1); print(hold(g,1,8,'Y'))
    for t in (28,29,30,31,32,33)*2:
        if all(both_destroyed(P,T[t]['obj'])): continue
        both_up(P); hold(g,1,8,'Y'); x,y,z=T[t]['pos']; ks=[k for d,k,px,py,pz in pads_near(g,x,z,60,1500) if py<y+80 and k!=51][:6]
        print('camera',t,cam31() if t==31 else shoot(P,g,1,T[t]['obj'],T[t]['pos'],ks,up=0,tries=2,fire='FIRE=15'),both_destroyed(P,T[t]['obj']),flush=True)
    step(P,'cams')
if 'death' in steps:
    print('guest dies', die_and_respawn(P,g,1)); print(inv(P)); step(P,'death')
def nat():
    c=by_num(h,0); return c and dict(pos=[round(v) for v in c[2]],act=c[3],flags='%08X'%h.u32(0x83062BC4),g=[round(v) for v in bpos(g,1)],dist=round(d2(c[2],bpos(g,1))))
if 'free' in steps or 'nat' in steps:
    print('Natalya',nat()); both_up(P); hold(g,1,8,'Y')
    for n in range(5):
        warp(g,16,face=T[3]['pos'][::2]); r=(clear(P,g,1,900,15,keep=(16,)),go(g,1,T[3]['pos'][0],T[3]['pos'][2]+85,15,15)); look_at(g,1,(T[3]['pos'][0],167,T[3]['pos'][2])); g.send('A'); time.sleep(.6); P.shot('freeA'); time.sleep(1.4); print('  try',n,r,doorst(g,NCELL),yaw(g,1))
        if doorst(g,NCELL)[0]>.5: break
    print('her door host',doorst(h,NCELL),'guest',doorst(g,NCELL)); step(P,'free')
    for n in range(4): print(nat()); time.sleep(2)
def flag(b): return h.u32(0x83062BC4)&b
def watch(secs,stop):
    t0=time.time(); last=None
    while time.time()-t0<secs:
        c=by_num(h,0); cg=by_num(g,0)
        if c is None: print('Natalya gone'); return True
        if last is None or d2(c[2],last)>500: print('  %3.0f s Natalya host'%(time.time()-t0),[round(v) for v in c[2]],'guest',cg and [round(v) for v in cg[2]],'act',c[3],'to guest',round(d2(c[2],bpos(g,1))),'flags %08X'%h.u32(0x83062BC4),flush=True); last=c[2]
        if stop(c): return True
        time.sleep(.4)
    return False
if 'nat' in steps:
    warp(h,102); near=lambda c: d2(c[2],bpos(g,1))<450
    for k in (100,93,11,13):
        warp(g,k); print('guest at pad',k,watch(60,lambda c: near(c) or flag(0x2000)))
        if flag(0x2000): break
    if not flag(0x2000): warp(g,66); print('guest at pad 66',watch(60,lambda c: near(c) or flag(0x2000)))
if 'nat' in steps or 'console' in steps:    # within 250 of pad 57 (pad 63 is, 66 isn't) and the Bond more than 40 off: she looks for the console (list 40D)
    for k in (63,66,63,13):
        if flag(0x2000): break
        warp(g,k); print('guest to pad',k,watch(35,lambda c: flag(0x2000) or (k==63 and d2(c[2],bpos(g,1))<200)))
    step(P,'console'); print('console flag 0x2000:',bool(flag(0x2000)))
if 'blow' in steps:                 # nobody leaves: the countdown runs out (trigger_explosions_around_bond), both press START when down
    t0=time.time(); last=None; shot=0; P.shot('cd0')
    while time.time()-t0<130:
        s=[x.u32(player(x,i)+480) for x in (h,g) for i in (0,1)]+[h.u32(0x82F1F920),g.u32(0x82F1F920),h.u32(0x8272B35C),g.u32(0x8272B35C),h.u32(0x830878DC),g.u32(0x830878DC)]
        if s!=last: print('  %5.1f s dead on host %s guest %s | camera %s menu %s state %s'%(time.time()-t0,s[0:2],s[2:4],s[4:6],s[6:8],s[8:10]),flush=True); last=s; shot<8 and P.shot('blow%d'%shot); shot+=1
        if s[6] in (13,14) and s[7] in (13,14): break
        for x,i in ((h,0),(g,1)):
            if x.u32(player(x,i)+480) and int(time.time()*2)%2==0 and s[8]<8: x.send('START')
        time.sleep(.25)
    time.sleep(1.5); P.shot('report'); print('status',status(P))
if 'exitdeath' in steps:            # the guest dies by the exit with the host standing there: coming back in the exit room must not end the mission
    er=pad_room(g,51); near=[q[1] for q in pads_near(g,0,-2383,0,2500) if pad_room(g,q[1])!=er][:4]; print('exit room %02X'%er,'pads outside near it',[(k,[round(v) for v in pad_pos(g,k)],'%02X'%pad_room(g,k)) for k in near])
    for x,i,k in ((h,0,near[0]),(g,1,near[1])): warp(x,k,face=(0,-4187))
    t=time.time()
    while time.time()-t<15 and max(math.dist(bpos(h,i),bpos(g,i)) for i in (0,1))>60: time.sleep(.2)
    print('both PCs agree after %.1f s'%(time.time()-t),[round(v) for v in bpos(h,0)],[round(v) for v in bpos(g,1)]); mark_respawns(P); print('respawn after',die_and_respawn(P,g,1))
    for _ in range(8): time.sleep(1); print('  guest',[round(v) for v in bpos(g,1)],'on host',[round(v) for v in bpos(h,1)],'camera',h.u32(0x82F1F920),g.u32(0x82F1F920),'state',h.u32(0x830878DC))
    for c in ('COOPA','COOPB'): print(c,[P.log_lines(c,w,3) for w in ('is back in room','counts for room','respawns beside','respawns at')])
    step(P,'exitdeath')
if 'exit' in steps:
    warp(g,50,face=(0,-4187)); time.sleep(2); P.shot('countdown'); print('guest',[round(v) for v in bpos(g,1)],nat())
    import subprocess; print(subprocess.run([sys.executable,'-I',sys.argv[1]+'/roomlist.py',sys.argv[2]],capture_output=True,text=True).stdout[-160:])
    warp(g,119,face=(0,-4187)); watch_end(P,'end',60)
crashes(P)
