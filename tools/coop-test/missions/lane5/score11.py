# score11.py <tools> <M> <R> <tag>: pictures of both windows while the match state is 11 (the second before the report)
import sys,time; sys.path.insert(0,sys.argv[1]); sys.path.insert(0,sys.argv[3])
from b2lib import *
P=Pair(sys.argv[2],sys.argv[3],sys.argv[4]); h,g=P.h,P.g; t0=time.time(); n=0
while time.time()-t0<150 and n<4:
    s=(h.u32(0x830878DC),g.u32(0x830878DC))
    if 11 in s:
        print(round(time.time()-t0,2),'state',s,'menu',h.u32(0x8272B35C),g.u32(0x8272B35C)); P.shot('sc%d'%n); n+=1
    else: time.sleep(.05)
time.sleep(4); P.shot('after'); print('menu',h.u32(0x8272B35C),g.u32(0x8272B35C))
