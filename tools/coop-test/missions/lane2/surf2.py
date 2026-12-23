# surf2.py <tools> <M> <R> <tag> [steps...]: Surface 2 (43) on 00 Agent: comms consoles, 4 cameras, helicopter mine, bunker door
# NET_STAGE=43 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from l2 import *
P=Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h,g=P.h,P.g
steps=[a for a in sys.argv[5:] if a!='hostmine'] or ['comms','cams','death','heli','exit']
MINER=(h,0) if 'hostmine' in sys.argv else (g,1)  # hostmine: the host plants the mine (guest's throw broken in builds up to 7001e7a)
ready(P); T=tags(P,30); step(P,'start')
if 'comms' in steps:
    print('host PP7', hold(h,0,5,'Y'), 'guest PP7', hold(g,1,5,'Y'))
    print('console 0 (host):', shoot(P,h,0,T[0]['obj'],T[0]['pos'],[18,274,275,19]), both_destroyed(P,T[0]['obj']))
    print('console 1 (guest):', shoot(P,g,1,T[1]['obj'],T[1]['pos'],[18,274,275,19]), both_destroyed(P,T[1]['obj']))
    step(P,'comms')
if 'cams' in steps:
    print('guest PP7', hold(g,1,5,'Y'))
    for t in (3,4,6,8,3,4,6,8):  # a second pass for one that was missed
        if all(both_destroyed(P,T[t]['obj'])): continue
        both_up(P); hold(g,1,5,'Y'); x,y,z=T[t]['pos']
        pads=[k for d,k,px,py,pz in pads_near(g,x,z,60,1500) if py<y+80][:6]
        print('camera',t,shoot(P,g,1,T[t]['obj'],T[t]['pos'],pads,up=0),both_destroyed(P,T[t]['obj']), flush=True)
    warp(g,232); step(P,'cams')  # away from the guards' grenades
if 'death' in steps:
    print('before', inv(P)); mark_respawns(P)
    print('guest respawn after', die_and_respawn(P,g,1), 's; carries', inv(P)); step(P,'death')
if 'heli' in steps:
    both_up(P)
    x,i=MINER
    if i==0: warp(g,18)
    print('miner','host' if i==0 else 'guest','mine in hand (Y):', hold(x,i,29,'Y'), weapon(x,i))
    hx,hy,hz=T[9]['pos']
    warp(x,232,face=(hx,hz)); walk_to(x,i,hx,hz,near=330,steps=40); print([round(v) for v in bpos(x,i)], 'dist %.0f'%d2(bpos(x,i),(hx,0,hz)))
    look_at(x,i,(hx,hy-100,hz)); P.shot('heli_before')
    x.send('FIRE=1'); time.sleep(3)
    print('attached guest', children(g,T[9]['prop']), 'host', children(h,T[9]['prop'])); step(P,'mine')
    warp(x,232,face=(hx,hz))
    print('heli blown: flag 0x800000 after', wait_flag(P,0x800000,20)); time.sleep(3); P.shot('blow1'); time.sleep(9)
    print('heli destroyed', both_destroyed(P,T[9]['obj']), 'tanks', [both_destroyed(P,T[t]['obj']) for t in range(14,20)]); step(P,'heli')
if 'heliskip' in steps:  # shortcut while the mine objective is broken: set the level script's flags on the host as the script would
    from poke import Poker
    Poker(h).w32(STAGE_FLAGS,(h.u32(STAGE_FLAGS)&~0x200)|0x100|0x800000); time.sleep(6); P.shot('blow1'); time.sleep(12)
    print('heli destroyed', both_destroyed(P,T[9]['obj']), 'tanks', [both_destroyed(P,T[t]['obj']) for t in range(14,20)]); step(P,'heliskip')
if 'exit' in steps:
    both_up(P)
    warp(g,3); g.send('L=0,32767,10'); P.shot('door')
    for t in range(12):
        time.sleep(1); 
        if h.u32(CAM)==7 and g.u32(CAM)==7: break
    step(P,'ending'); time.sleep(3); P.shot('ending2')
    print(debrief(P,40,(g,'A',4)))
crashes(P)
