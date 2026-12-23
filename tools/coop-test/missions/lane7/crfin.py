# attach: the dead Bond comes back; then <who> goes down to the lowest platform (Trevelyan dead or alive: shoots him); does the mission end complete?
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3]); who = int(sys.argv[5]); sys.argv = sys.argv[:5]
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; x = T.x[who]
for i, y in enumerate(T.x):
    for k in range(6):
        if y.u32(player(y, i) + 480) == 0: break
        y.send('START'); time.sleep(1.5)
print('up', [y.u32(player(y, i) + 480) for i, y in enumerate(T.x)], [[round(v) for v in bpos(y, i)] for i, y in enumerate(T.x)])
for i in (0, 1): T.god(i, True)
T.gun(who); warp(x, 116, face=(-42, -64)); time.sleep(3); t = time.time()
while time.time() - t < 60 and T.alive(0) and not T.over():
    if bpos(x, who)[1] < -2700: print('fell again'); break
    T.snipe(who, 0, shots=1, gap=.2)
print('Trevelyan alive', T.alive(0), T.flagtext())
print('debrief reached:', T.ending('fin', 60)); P.report('end'); print('crashes:', T.crashed())
