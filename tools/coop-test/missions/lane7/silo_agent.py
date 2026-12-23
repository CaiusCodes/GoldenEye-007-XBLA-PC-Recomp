# silo_agent.py <T> <M> <R> <tag>: Silo on Agent: the guest's plastique starts the countdown on both PCs; when it runs out the mission fails
import sys, struct
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
from poke import Poker
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
T = lambda x: round(x.f32(0x82F34380) / 60)
def items(x):
    out = []; p = x.u32(0x82F3038C); n = 0
    def one(p, par):
        o = x.u32(p + 8); it = x.u8(o + 128) if o else 0
        if it in (27, 28, 29, 33, 34, 47): out.append('item %d model %d id %X on %08X run %08X at %s' % (it, x.u32(o + 4) >> 16, x.u32(p + 64), par, x.u32(o + 100), [round(x.f32(p + 12 + 4 * k)) for k in range(3)]))
    while p and n < 3000:
        n += 1
        if x.u8(p) == 4: one(p, 0)
        c = x.u32(p + 36)
        while c: one(c, p) if x.u8(c) == 4 else None; c = x.u32(c + 40)
        p = x.u32(p + 40)
    return out
boot(P); warp(h, 0); warp(g, 4); time.sleep(.8)
hold(g, 1, 34, 'B'); time.sleep(1.7); tilt(g, 1, -25); g.send('FIRE=1'); time.sleep(5)
print('host ', T(h), items(h)); print('guest', T(g), items(g)); P.shot('thrown'); warp(g, 1)
time.sleep(4); print('countdown host / guest', T(h), T(g), flush=True)
for x in (h, g): x.send('CVAR=ge_coop_test_god=false'); Poker(x).w32(0x82F34380, struct.unpack('>I', struct.pack('>f', 5 * 60.0))[0])
t0 = time.time(); last = None; k = 0
while time.time() - t0 < 75 and h.alive() and g.alive():
    d = [x.u32(player(x, i) + 480) if player(x, i) else None for x, i in ((h, 0), (g, 1))]
    s = (d, h.u32(CAM), g.u32(CAM), h.u32(0x8272B35C), g.u32(0x8272B35C), T(h), T(g))
    if s[:5] != (last or s)[:5] or last is None: print('  %5.1f down host/guest %s cam %s %s menu %s %s clock %s %s' % ((time.time() - t0,) + s), flush=True)
    last = s
    for x, dd in ((h, d[0]), (g, d[1])):
        if dd: x.send('START')
    if h.u32(0x8272B35C) == 13: break
    time.sleep(1)
time.sleep(2); P.shot('end'); print(grep(P, 'COOPA', 'GECOOP rules|mission|every Bond', 6)); print('alive', h.alive(), g.alive())
