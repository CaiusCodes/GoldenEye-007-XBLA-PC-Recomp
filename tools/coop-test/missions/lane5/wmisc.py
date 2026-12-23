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
    for q, w, pos in weapons_on_floor(x):
        if w == 29:
            o = x.u32(q + 8); out.append(((x.u32(o + 100) >> 17) & 3, x.u32(q + 64), [round(v) for v in pos]))
    return sorted(out)
def show(t): print(t, '\n    host ', mines(h), '\n    guest', mines(g), flush=True)
def blasts(x, old): return [([round(v) for v in pos]) for q, t, o, ot, pos in props(x, (7,)) if q not in old]
boot()
warp(h, 94); warp(g, 92); time.sleep(3)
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
# taser
for i, x in enumerate(X):
    print(N[i], 'taser in hand:', give(x, i, 31))
    for tries in range(3):
        me = bondpos(h, i); near = living(h, me, 3000)
        if not near: print('no guard'); break
        d, q = near[0]; s = guard(h, q); pd = pads_near(h, s['pos'][0], s['pos'][2], 60, 180, s['pos'][1])
        if not pd: continue
        warp(x, pd[0][1], face=(s['pos'][0], s['pos'][2])); time.sleep(1.2); lq = q if x is h else gprop(P, q)
        a = guard(h, q); b = guard(g, gprop(P, q)); fire_at(x, i, lq, pulls=2, secs=2.5); time.sleep(.5)
        print('  %s taser at %d: host %s -> %s | guest %s -> %s' % (N[i], d, gs(a), gs(guard(h, q)), gs(b), gs(guard(g, gprop(P, q)))), flush=True)
print('alive', h.alive(), g.alive(), hp(h, 0), hp(g, 1))
