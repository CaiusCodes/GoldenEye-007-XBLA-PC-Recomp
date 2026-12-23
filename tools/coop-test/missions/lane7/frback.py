# frback.py T M R tag victims(0,1,01): Frigate: Bonds die in the engine room and come back at the start = the exit; the mission must go on.
# Then the last victim walks out of the boat and back in: the mission ends.
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; X = (h, g); vic = [int(c) for c in sys.argv[5]]
boot(P)
def room(y, i):
    t = y.u32(y.u32(player(y, i) + 428) + 24); return y.u8(t + 3) if t else -1
def st(): return [(y.u32(player(y, i) + 480), room(y, i)) if player(y, i) else None for y in X for i in (0, 1)], [y.u32(0x8272B35C) for y in X]
warp(h, 108); warp(g, 113 if len(vic) == 1 else 108); time.sleep(9); print('before', st())
for y in X: y.send('CVAR=ge_coop_test_god=false')
time.sleep(.3)
for v in vic: X[v].send('HARM=2')
time.sleep(5)
for k in range(4):
    for v in vic:
        if X[v].u32(player(X[v], v) + 480): X[v].send('START')
    time.sleep(1.2)
print('back', st())
for y in X: y.send('CVAR=ge_coop_test_god=true')
time.sleep(10); print('10 s later', st(), 'mission over:', grep(P, 'COOPA', 'mission over', 1))
v = vic[-1]; o = 1 - v
if len(vic) > 1: warp(X[o], 108)
warp(X[v], 108); time.sleep(10); print('out of the boat', st()); warp(X[v], 153); time.sleep(12); print('in the boat again', st())
for c in ('COOPA', 'COOPB'):
    for l in grep(P, c, 'respawns at|is back in room|counts for|mission over|level.s end asked|ended the level', 12): print('  ', c, l[12:24], l.split('GECOOP')[-1][:150])
print('alive', h.alive(), g.alive())
