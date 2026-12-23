# The guest's Bond walks toward the nearest guard; print both Bonds' health on both copies every second.
import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, players, find_pid
from aimlib import *
hf, gf = sys.argv[1], sys.argv[2]
secs = int(sys.argv[3]) if len(sys.argv) > 3 else 20
h = attach(hf, find_pid(hf)); g2 = attach(gf, find_pid(gf)); gp = players(g2)[1]
if os.environ.get('BH_GUESTGOD') != '1': g2.send('CVAR=ge_coop_test_god=false')
if 'BH_TARGET' in os.environ: h.send('CVAR=ge_coop_test_target=%s' % os.environ['BH_TARGET'])
walk = os.environ.get('BH_WALK', '1') == '1'
for _ in range(int(os.environ.get('BH_SHOTS', '0'))):
    g2.send('RT'); time.sleep(0.5)
def hp(g):
    return ' '.join('p%d %.2f/%.2f%s' % (i, g.f32(p + 484), g.f32(p + 488), ' DEAD' if g.u32(p + 480) else '') for i, p in enumerate(players(g)) if p)
t0 = time.time(); k = 0
while time.time() - t0 < secs:
    t = nearest(g2, gp)
    e, d = aim(g2, gp, t, tol=6) if walk else (0, 0)
    if not walk:
        time.sleep(1.0)
    elif d > 300:
        for _ in range(4): g2.send('SUP'); time.sleep(0.1)
    else:
        time.sleep(0.4)
    k += 1
    if k % 2 == 0: print('%4.1fs guard %08X %d away | host sees %s | guest sees %s' % (time.time() - t0, t, d, hp(h), hp(g2)), flush=True)
