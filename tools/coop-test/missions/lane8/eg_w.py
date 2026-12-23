# pad 69 test, after egyptian.py's phase pW (HpW): solver on the last tile, the other Bond in pad 69's room. arg 5: solver 0/1
import sys; sys.path.insert(0,sys.argv[3]); from lib8 import *
S=int(sys.argv[5]); O=1-S; x=X[S]
tags=tagged(P,30); d=tags[1][0]
def sample(secs,note):
    T=time.time(); mx=[0,0]; un=[0,0]; n=0; last=[None,None]; ch=[0,0]
    while time.time()-T<secs:
        n+=1
        for k,y in enumerate(X):
            mx[k]=max(mx[k],y.f32(d+0xB4)); u=not y.u32(tags[4][0]+8)&0x100000; un[k]+=u; ch[k]+=last[k] is not None and u!=last[k]; last[k]=u
        time.sleep(.03)
    say(note,'case at most open host %.2f guest %.2f; gun collectable in host %d%% guest %d%% of the samples, changes %s'%(mx[0],mx[1],100*un[0]//n,100*un[1]//n,ch),'solver at',[round(v) for v in bpos(x,S)])
sample(8,'solver on the last tile:'); P.shot('shut')
go(S,[(2400,2450),(2600,2450),(2590,2480)],near=25,secs=8); sample(8,'solver at the gun:'); print(inv(x,S)[-2:])
go(S,[(2600,2450),(2400,2450),(2394,2601)],near=20,secs=8); warp(X[O],149); step(X[O]); say(NAME[O],'has left pad 69'); sample(4,'solver on the last tile, nobody at pad 69:')
go(S,[(2400,2450),(2600,2450),(2590,2480)],near=25,secs=8); time.sleep(1); say('solver at the gun',inv(x,S)); P.report('gun')
