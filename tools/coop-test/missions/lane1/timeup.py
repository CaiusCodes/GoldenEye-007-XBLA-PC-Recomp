# Silo: the countdown runs out: timeup.py ... <tag>  (run with DIFF=0 SKIP=false)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
T = lambda x: round(x.f32(0x82F34380) / 60)
if 'attach' not in sys.argv: boot(P)
warp(g, 4); time.sleep(.8)
hold(g, 1, 34, 'B'); time.sleep(1.7); tilt(g, 1, -25); g.send('FIRE=1'); time.sleep(3); warp(g, 1); warp(h, 0); print('countdown', T(h), T(g))
for _ in range(40):
    if T(h) > 0 and T(g) > 0: break
    time.sleep(.5)
print('both running: countdown', T(h), T(g), time.strftime('%H:%M:%S'), flush=True)
while T(h) > 14 or T(g) > 14: time.sleep(2)
for x in (h, g): x.send('CVAR=ge_coop_test_god=false')     # only now, so that no guard kills them before
P.shot('tl14'); print('countdown', T(h), T(g), 'alive', h.alive(), g.alive()); t0 = time.time(); last = None
st = lambda x, i: (x.u32(0x82F1F920), x.u32(player(x, i) + 480) if player(x, i) else None)
k = 0; nx = {}
while time.time() - t0 < 110:
    s = (st(h, 0), st(g, 1), st(h, 1), st(g, 0), T(h) > 0, T(g) > 0)
    if s != last: last = s; print('  %5.1f host (cam, down) %s guest %s | host sees guest %s, guest sees host %s | countdown running %s %s' % ((time.time() - t0,) + s), flush=True)
    if time.time() - t0 > 16 + 6 * k and k < 6: P.shot('up%d' % k); k += 1
    if not (h.alive() and g.alive()): print('A COPY IS GONE'); break
    if grep(P, 'COOPA', 'mission over', 1): print('  %5.1f mission over' % (time.time() - t0)); break
    for x, i in ((h, 0), (g, 1)):
        if player(x, i) and x.u32(player(x, i) + 480) and time.time() > nx.get(i, 0): x.send('START'); nx[i] = time.time() + 1.5
    time.sleep(.3)
P.report('after the countdown'); print(grep(P, 'COOPA', 'mission over', 1), grep(P, 'COOPB', 'level.s end', 1))
for c in ('COOPA', 'COOPB'): print(c, [l[12:24] + l.split('GECOOP')[-1][:120] for l in grep(P, c, 'respawn player|respawns |mission over|debrief: mission', 6)])
time.sleep(6); P.shot('failed')
