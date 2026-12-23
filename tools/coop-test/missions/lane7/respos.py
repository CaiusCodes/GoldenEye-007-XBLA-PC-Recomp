# respos.py T M R tag who(0/1) victim pad, mate pad: kill a Bond far from the start, respawn, and trace his place on both PCs
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; X = (h, g); who = int(sys.argv[5]); x = X[who]
boot(P)
def room(y, i):
    t = y.u32(y.u32(player(y, i) + 428) + 24); return y.u8(t + 3) if t else -1
print('start rooms', [(room(y, i)) for y in X for i in (0, 1)], 'pad 153 room', h.u8(h.u32(h.u32(0x82F303B8) + 44 * 153 + 40) + 3), '149', h.u8(h.u32(h.u32(0x82F303B8) + 44 * 149 + 40) + 3))
warp(X[1 - who], int(sys.argv[7])); warp(x, int(sys.argv[6])); time.sleep(8)
for y in X: y.send('CVAR=ge_coop_test_god=false')
time.sleep(.3); x.send('HARM=2'); time.sleep(5); t0 = time.time(); last = None; ns = 0
while time.time() - t0 < 14:
    if time.time() > ns and x.u32(player(x, who) + 480): x.send('START'); ns = time.time() + 1.5
    s = [(y.u32(player(y, who) + 480), room(y, who), [round(v) for v in bondpos(y, who)]) for y in X]
    if s != last: print('%6.2f host %s | guest %s' % ((time.time() - t0,) + tuple(s)), flush=True); last = s
    time.sleep(.03)
