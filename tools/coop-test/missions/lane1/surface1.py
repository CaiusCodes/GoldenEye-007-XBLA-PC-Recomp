# Surface 1 (stage 36) on 00 Agent, start to end: the host powers down the dish; the guest takes the safe key, dies and
# comes back with it, shoots the officer for the hut key, opens the hut and the safe, takes the plans, shoots the vent's
# four padlocks and drops in. Real actions only (moves between places by warp).
# Usage: surface1.py <tools> <M> <R> <tag> [nodie]
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
boot(P)
N = Nav(h)
P.report('start'); compare(P, 'start')
KEY = (-10577, 191, -19225); DISH = (2621, 730, -11167)
SAFE = (5348, 105, -18796); PLANS = (5349, 106, -18831); VENT = (6830, 299, -5441)
# host: the dish console
warp(h, 283)
N.go(h, 0, (2527, 675, -11169), near=25, secs=20)
face(h, 0, DISH); press(h, 'A', 1.5)
P.report('dish by the host'); P.shot('dish')
warp(h, 1)
# guest: the safe key
warp(g, 0); N.go(g, 1, KEY, near=60, secs=15); time.sleep(1)
print('key left on guest/host:', len(near(g, KEY, 30, 4)), len(near(h, KEY, 30, 4)))
P.report('safe key')
if 'nodie' not in sys.argv:
    die_and_respawn(P, 1)
    P.report('after the death'); print('   KIA flag', h.u32(KIA), g.u32(KIA))
# guest: the officer with the hut key
g.send('CVAR=ge_coop_test_warp_chr=18'); time.sleep(1)
kill(g, 1, find_body(g, 18)); time.sleep(2.5)
print(inv(P)); stats(P)
if 'kills' in sys.argv:  # one more guard by the guest, one by the host, for the statistics
    for x, i in ((g, 1), (h, 0)):
        x.send('CVAR=ge_coop_test_warp_chr=21'); time.sleep(1)
        b = bondpos(x, i)
        c = sorted(chrs(x, 21), key=lambda q: math.dist(q[2], b))
        kill(x, i, c[0]); time.sleep(3); stats(P)
    warp(h, 1)
# guest: hut, safe, plans
warp(g, 260); N.go(g, 1, (5600, 68, -18190), near=30, secs=25)
face(g, 1, (5499, 175, -18162)); press(g, 'A', 2)
hut = near(h, (5499, 150, -18162), 60, 1)[0][1:]
print('hut door host', door_line(h, hut), 'guest', door_line(g, hut)); P.shot('hut')
N.go(g, 1, (5349, 68, -18690), near=30, secs=40)
face(g, 1, (SAFE[0], SAFE[1] + 15, SAFE[2])); press(g, 'A', 3)
sd = [q for q in props(h, 1) if q[4] == 293][0]
print('safe door host', door_line(h, sd), 'guest', door_line(g, sd))
drive(g, 30, ly=32767); time.sleep(1.5)
P.report('plans'); P.shot('plans'); compare(P, 'plans')
# guest: the vent tower
warp(g, 47); hold(g, 1, 5, 'Y')
locks = [q for q in props(g, 3) if q[4] == 63 and math.hypot(q[5][0] - 6825, q[5][2] + 5441) < 400]
for q in sorted(locks, key=lambda q: math.hypot(q[5][0] - 6826, q[5][2] + 5241)):
    n = 0
    while not destroyed(g, q[2]) and n < 8:
        face(g, 1, (q[5][0], q[5][1] + 2, q[5][2]), tol=0.6); g.send('FIRE=1'); n += 1; time.sleep(0.6)
    print('   lock %s: %d shots, destroyed guest %s host %s' % ([round(v) for v in q[5]], n, destroyed(g, q[2]), destroyed(h, q[2])))
P.report('locks'); compare(P, 'locks'); stats(P)
face(g, 1, VENT); press(g, 'A', 0.1)
drive(g, 60, ly=32767)
finish(P, sys.argv[3], 's1')
print('   KIA flag', h.u32(KIA), g.u32(KIA))
