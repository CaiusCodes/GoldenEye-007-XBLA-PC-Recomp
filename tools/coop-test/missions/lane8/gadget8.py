# gadget8.py: does a gadget used on an object count, by where the OTHER Bond is and looks? Aztec, floppy (50) on the launch computer (tag 15).
import sys,glob,os; sys.path.insert(0,sys.argv[3]); from lib8 import *
tags=tagged(P,30); q=tags[15][5]
def log(who):
    d=os.path.join(sys.argv[2],('COOPA','COOPB')[who],'logs'); return max(glob.glob(d+'/*.log'),key=os.path.getmtime)
def uses(who,since): return sum(1 for l in open(log(who),errors='replace').read()[since:].splitlines() if 'gadget: player %d used'%who in l)
def place(who):
    x=X[who]; warp(x,45,face=(q[0],q[2])); snap(x,who,*q,rounds=2); go(who,[(-6780+60*(1-2*who),760)],near=35,secs=2); snap(x,who,*q,rounds=3)
def away(who): warp(X[who],130,face=(6000,130))
def trial(who,note,n=5):
    x=X[who]; hold(x,who,50,'B'); ok=started=0; ds=[]
    for k in range(3*n):
        if len(ds)==n: break
        place(who); d=round(math.hypot(bpos(x,who)[0]-q[0],bpos(x,who)[2]-q[2]))
        if d>180: continue   # out of reach (the game's limit is 200)
        ds.append(d); s=os.path.getsize(log(who)); s=len(open(log(who),errors='replace').read()); x.send('FIRE=6'); T=time.time(); st=0
        while time.time()-T<1.0: st|=x.u32(player(x,who)+2380)==36
        started+=st; ok+=uses(who,s)>0
    say(note,'| %s: item use started %d of %d, object found %d of %d'%(NAME[who],started,len(ds),ok,len(ds)),'distances',ds)
def order(v):
    for x in X: x.send('CVAR=ge_coop_shown_first=%s'%v)
    time.sleep(.5)
W8=[int(c) for c in (sys.argv[5] if len(sys.argv)>5 else '10')]
for who in W8:
    away(1-who); trial(who,'teammate far away'); order('false'); trial(who,'teammate far away, ge_coop_shown_first=false'); order('true')
