# arch.py <tools> <M> <R> <tag> [steps...]: Archives (24) on 00 Agent, start to end
# NET_STAGE=24 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
from objlib import pad_pos
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
steps=sys.argv[5:] or 'look'.split()
ready(P); T=tags(P,20)
FL=lambda x: x.u32(0x83062BC4)
def who(x,body=None): return [(chrnum(x,c[1]),x.u8(c[1]+15),c[3],[round(v) for v in c[2]]) for c in chrs(x) if body is None or x.u8(c[1]+15)==body]
def follow(secs,stop,say=5):
    t0=time.time(); last=0
    while time.time()-t0<secs:
        f=FL(h),FL(g)
        if stop(f[0]): break
        if time.time()-last>say: last=time.time(); print('   %3.0f s flags host %08X guest %08X'%(time.time()-t0,*f),'status',status(P),'guest',[round(v) for v in bpos(g,1)],flush=True)
        time.sleep(.5)
    return time.time()-t0
if 'look' in steps:
    for x in (h,g): print('chrs',who(x))
    print('tags',{k:(v['type'],v['pos'],'%08X'%v['obj']) for k,v in T.items()}); print('carried',[(a,b,'%X'%c,t,i) for a,b,c,o,t,i in carried(h) if t==4 or t not in (8,)])
    print('pads',{k:([round(v) for v in pad_pos(g,k)],'%02X'%(pad_room(g,k) or 0)) for k in (152,183,208)}); print(inv(P)); step(P,'start')
def has(i,prop): return '%08X'%prop in str(inv(P)[i].get(i,''))
def keyprop(bits):
    l=[r for r in carried(h) if r[4]==4 and int(r[5],16)==bits]; return l[0][2] if l else None
def doors_near(x,X,Z,r): return [('%08X'%q[2],[round(v) for v in q[4]],hex(x.u32(q[2]+0x9C)),doorst(x,q[2])) for q in props(x,(1,)) if d2(q[4],(X,0,Z))<r]
if 'room' in steps:                 # the interrogation room: gun from the desk, the guards, the door
    print('doors',doors_near(h,100,1050,900)); print('desk gun',pick_up(P,g,1,T[0]['prop']),'clip',pick_up(P,g,1,T[1]['prop']),inv(P)[1]); P.shot('desk')
    ammo(g,1); it=[k for k in (4,5,6,7,8) if 'w%d '%k in inv(P)[1][1][1]]; print('gun',it); K=keyprop(2)
    for n in (14,15): print('guard',n,gun_kill(P,g,1,n,40,item=it[0]))
    print('key 2',K and pick_up(P,g,1,K),inv(P)[1]); step(P,'room')
D=[q[2] for q in props(h,(1,)) if d2(q[4],(-364,0,1269))<60][0]
def door(x,i):
    warp(x,150,face=(-364,1269)); go(x,i,-290,1270,25,6); look_at(x,i,(-364,bpos(x,i)[1],1269)); x.send('A'); time.sleep(1.5); return [round(v) for v in bpos(x,i)],doorst(h,D),doorst(g,D)
if 'locked' in steps:               # nobody has the key: both Bonds press A on the cell door
    print('locked: host',door(h,0)); P.shot('locked'); warp(h,197); print('locked: guest',door(g,1))
if 'out' in steps:                  # the guest opens it with the guard's key, the host walks out first (objective a)
    print('guest opens',door(g,1)); P.shot('door'); warp(g,197); warp(h,150,face=(-364,1269)); print('host',go(h,0,-422,1272,30,20),go(h,0,-582,1275,30,12)); time.sleep(1); step(P,'out')
if 'hunt' in steps:                 # the guest shoots the guards near the ways to be walked, never Natalya (0) or Mishkin (1)
    'w8 ' in inv(P)[1][1][1] or print('guard 13 (AK)',gun_kill(P,g,1,13,30,item=4),'AK',get_gun(P,g,1)); ammo(g,1,300); it=[k for k in (8,17,6,4) if 'w%d '%k in inv(P)[1][1][1]][0]; t=time.time(); res=[]
    import os
    for n in ([int(q) for q in os.environ['HUNT'].split(',')] if os.environ.get('HUNT') else (3,2,27,19,4,6,25,23,21,22,5,20,24,7,8,28,29,9,10,16,17,18,12,11,26)):
        if time.time()-t>150: print('time up before',n); break
        c=by_num(h,n)
        if c is None or c[3] in (4,5): continue
        both_up(P); ammo(g,1,300); r=gun_kill(P,g,1,n,14,item=it); res.append((n,r[0]))
    print('hunt',res,'gun',it,'left',[(q[0],q[3]) for q in who(h) if q[2] not in (4,5)]); both_up(P); step(P,'hunt')
if 'last' in steps:                 # the stragglers: from every pad around, two bursts each
    for n in (27,23,12,11):
        t=time.time(); k=0
        while time.time()-t<30:
            c=by_num(h,n)
            if c is None or c[3] in (4,5): break
            ks=pads_near(g,c[2][0],c[2][2],80,900,y=c[2][1],dy=400); a=ks[k%len(ks)][1]; k+=1
            warp(g,a,face=(c[2][0],c[2][2])); hold(g,1,8,'Y')
            for _ in range(2):
                c=by_num(h,n) or c; look_at(g,1,(c[2][0],c[2][1]+40,c[2][2])); g.send('FIRE=20'); time.sleep(.6)
        c=by_num(h,n); print('guard',n,c and (c[3],[round(v) for v in c[2]]),'after %.0f s'%(time.time()-t),k)
    both_up(P); step(P,'last')
if 'mish' in steps or 'hostmish' in steps:   # Mishkin in the library: nobody shoots near him; the guest (mish) or the host (hostmish) talks to him
    S,si=(h,0) if 'hostmish' in steps else (g,1)
    m=who(h,19); m=[q for q in m if q[0]==1]; print('Mishkin',m,who(g,19)[-1:],'near him',[(q[0],q[1],round(d2(q[3],m[0][3])),q[3]) for q in who(h) if d2(q[3],m[0][3])<1500])
    a=pad_pos(g,73); print('pad 73',[round(v) for v in a],'%02X'%pad_room(g,73),'pads there',[q[1] for q in pads_near(g,m[0][3][0],m[0][3][2],0,1500) if pad_room(g,q[1])==pad_room(g,73)])
    both_up(P); warp(g if S is h else h,197); hold(S,si,1,'Y'); X,Y,Z=m[0][3]; ks=pads_near(g,X,Z,60,900,y=Y,dy=200); print([(q[1],round(q[0])) for q in ks[:6]]); warp(S,ks[0][1],face=(X,Z)); time.sleep(1); P.shot('mish0')
    t=time.time(); last=0; K=T[4]['prop']; got=None
    while time.time()-t<75:
        m=by_num(h,1); d=d2(m[2],bpos(S,si)) if m else -1
        if m and d>40*1.82*10*.8 and time.time()-last>2: go(S,si,m[2][0],m[2][2],150,6)
        if got is None and '%08X'%K in str(inv(P)): got=round(time.time()-t,1); print('  key 4 after',got,'s: inv',inv(P)); P.shot('mishkey')
        if time.time()-last>4: last=time.time(); print('   %3.0f s Mishkin'%(time.time()-t),m and [round(v) for v in m[2]],'action',m and m[3],'Bond at',round(d),'flags %08X %08X'%(FL(h),FL(g)),'room %s'%status(P)[0]); P.shot('mish%d'%(1+int(time.time()-t)//8))
        if FL(h)&0x800 and not m: break
        if FL(h)&0x1000: print('Mishkin dead or hostile'); break
        time.sleep(.3)
    step(P,'mish')
if 'unlock' in steps:               # SHORTCUT: the safe's lock word cleared on both PCs
    from poke import Poker
    for x in (h,g): Poker(x).w32(T[3]['obj']+0x9C,0)
    print('SHORTCUT: safe unlocked by hand')
if 'safe' in steps:                 # the guest (or the host) opens the safe and the guest takes the recorder
    d=T[3]['obj']; X,Y,Z=T[3]['pos']; ks=pads_near(g,X,Z,60,700,y=Y,dy=200); print('safe',T[3]['pos'],'lock',hex(h.u32(d+0x9C)),doorst(h,d),[(q[1],round(q[0])) for q in ks[:6]],inv(P))
    for x,i,o in ((g,1,h),(h,0,g)):
        warp(o,150); warp(x,73,face=(X,Z)); look_at(x,i,(X,Y+20,Z)); time.sleep(.4); x.send('A'); time.sleep(.7); P.shot('safe%d'%i); time.sleep(1.5); print('  ',('host','guest')[i],'pressed A: safe door host',doorst(h,d),'guest',doorst(g,d))
        if doorst(h,d)[0]>.1: break
    P.shot('safeopen'); print('recorder',pick_up(P,g,1,T[2]['prop']),inv(P),'lies on host',[r for r in props(h) if r[0]==T[2]['prop']]); step(P,'safe')
if 'pads' in steps:
    print('door pads',[(q[1],round(q[0]),[round(v) for v in pad_pos(g,q[1])],'%02X'%(pad_room(g,q[1]) or 0)) for q in pads_near(g,-364,1269,0,500)][:14])
    print('exit pads',[(q[1],round(q[0]),[round(v) for v in pad_pos(g,q[1])],'%02X'%(pad_room(g,q[1]) or 0)) for q in pads_near(g,304,-2305,0,2500)][:20])
    print('Nat pads',[(q[1],round(q[0]),[round(v) for v in pad_pos(g,q[1])],'%02X'%(pad_room(g,q[1]) or 0)) for q in pads_near(g,-3420,-3617,0,2500)][:16]); print('chrs',who(h))
if 'die' in steps:                  # the guest dies with the recorder and the keys
    mark_respawns(P); print('before',inv(P)[1][1]); r=die_and_respawn(P,g,1); time.sleep(1); print('respawn after',r,'s:',inv(P)); step(P,'die'); get_gun(P,g,1); print('gun',inv(P)[1][1])
if 'killnat' in steps:              # failure: the guest shoots Natalya, then leaves by the window
    for n in (9,10): print('guard',n,gun_kill(P,g,1,n,25,item=4))
    both_up(P); print('Natalya shot',gun_kill(P,g,1,0,40,item=4)); time.sleep(2); P.shot('natdead'); print('Natalya',who(h,16),who(g,16)); step(P,'killnat')
if 'hostdie' in steps:              # the host dies too: every Bond has then died once
    mark_respawns(P); print('before',inv(P)[0][0]); r=die_and_respawn(P,h,0); time.sleep(1); print('host respawn after',r,'s:',inv(P)); step(P,'hostdie')
if 'nat' in steps:                  # find Natalya, she follows the guest
    n=who(h,16); X,Y,Z=n[0][3]; ks=[q for q in pads_near(g,X,Z,100,900,y=Y,dy=200) if pad_room(g,q[1])==pad_room(g,183)]; print('Natalya',n,who(g,16),[(q[1],round(q[0])) for q in ks[:6]])
    warp(g,ks[0][1],face=(X,Z)); look_at(g,1,(X,Y+60,Z)); t=follow(30,lambda f:f&0x100,3); print('seen after %.0f s'%t); P.shot('nat0')
    t=follow(30,lambda f:f&0x400,3); print('follows after %.0f s'%t); time.sleep(2); P.shot('nat1'); step(P,'nat')
def lead(goal,secs=240,near=250,stops=()):   # the guest walks Natalya along: warp from pad to pad, wait until she is near
    t0=time.time()
    for k in list(stops)+[goal]:
        a=pad_pos(g,k); warp(g,k); t=time.time(); last=0
        while time.time()-t<60 and time.time()-t0<secs:
            n=who(h,16)
            if not n: print('Natalya gone'); return False
            d=d2(n[0][3],bpos(g,1))
            if time.time()-last>5: last=time.time(); print('   pad',k,'%3.0f s'%(time.time()-t),'Natalya',n[0],'to guest',round(d),'flags %08X %08X'%(FL(h),FL(g)),flush=True)
            if d<near: break
            time.sleep(.3)
    return d<near
if 'lead' in steps:                 # Natalya along to the exit: the guest goes on to pad 65 (outside the exit room), the host waits far off
    warp(h,150); n=who(h,16); X,Y,Z=n[0][3]; ks=pads_near(g,X,Z,60,900,y=Y,dy=200); print('Natalya',n,who(g,16)); warp(g,ks[0][1],face=(X,Z)); t=follow(20,lambda f:f&0x400,4); print('follows',bool(FL(h)&0x400))
    print('lead',lead(65,170,400,stops=(60,55,62,58,63,64))); P.shot('lead'); step(P,'lead')
if 'hostexit' in steps:             # the host walks out by the window, Natalya and the guest near it
    ks=pad_pos(h,208); warp(h,65,face=(ks[0],ks[2])); P.shot('exit0'); print('host walks',go(h,0,ks[0],ks[2],60,20)); (h.u32(0x82F1F920)==4 and g.u32(0x82F1F920)==4) and warp(h,208); watch_end(P,'end',45)
if 'exit' in steps:                 # into the exit room (pad 208, room 40): the window at the passage's end
    b=pad_pos(g,65); print('exit room %02X'%pad_room(g,208),'flags %08X'%FL(h)); warp(g,65,face=tuple(pad_pos(g,208)[k] for k in (0,2))); P.shot('exit0'); a=pad_pos(g,208); print('walks to the window',go(g,1,a[0],a[2],60,20)); (P.h.u32(0x82F1F920)==4 and P.g.u32(0x82F1F920)==4 and FL(h)) and warp(g,208); watch_end(P,'end',45)
crashes(P)
