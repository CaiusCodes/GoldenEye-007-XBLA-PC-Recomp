# Remote mines of both players with one detonator, then the taser. wmisc.py T M R tag   (stage 33)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from w6lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; X = (h, g); N = ('host', 'guest')
def boot():
    t0 = time.time()
    while time.time() - t0 < 60 and not all(x.u32(player(x, i)) and x.u32(0x82F1F920) == 4 for i, x in enumerate(X)): time.sleep(.5)
    time.sleep(3)
def mines(x):
    out = []
    def one(q, dep):
        n = 0
        while q and n < 3000:
            n += 1
            if x.u8(q) == 4:
                o = x.u32(q + 8)
                if o and x.u8(o + 128) == 29: out.append(((x.u32(o + 100) >> 17) & 3, x.u32(q + 64), [round(x.f32(q + 12 + 4 * k)) for k in range(3)]))
            if dep < 3 and x.u32(q + 36): one(x.u32(q + 36), dep + 1)
            q = x.u32(q + 40)
    one(x.u32(PROPS), 0)
    return sorted(out)
def show(t): print(t, '\n    host ', mines(h), '\n    guest', mines(g), flush=True)
def blasts(x, old): return [([round(v) for v in pos]) for q, t, o, ot, pos in props(x, (7,)) if q not in old]
boot()
a0 = pad_pos(h, 92); far = pads_near(h, a0[0], a0[2], 3000, 6000)
warp(g, 92); warp(h, far[0][1]); time.sleep(6); print('Bonds apart', round(d2(bondpos(h, 0), bondpos(h, 1))), 'copies apart', [round(d2(bondpos(h, i), bondpos(g, i))) for i in (0, 1)])
for i, x in enumerate(X):
    print(N[i], 'remote mines in hand:', give(x, i, 29))
    for turn in (0, 60):
        look(x, i, yaw(x, i) + turn, -40); time.sleep(.3); x.send('FIRE=1'); time.sleep(1.6)
time.sleep(2); show('thrown')
for i, x in ((1, g), (0, h)):
    print(N[i], 'detonator in hand:', give(x, i, 30)); old = [{q for q, *_ in props(y, (7,))} for y in X]; seen = [set(), set()]
    x.send('FIRE=1'); t0 = time.time()
    while time.time() - t0 < 4:
        for k, y in enumerate(X):
            for b in blasts(y, old[k]): seen[k].add(tuple(b))
        time.sleep(.01)
    print('  blasts seen on host', sorted(seen[0]), 'on guest', sorted(seen[1])); show('after the %s detonated' % N[i])
print('alive', h.alive(), g.alive(), hp(h, 0), hp(g, 1))
