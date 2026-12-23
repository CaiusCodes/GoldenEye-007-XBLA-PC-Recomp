# Who looks like whom: on N running co-op copies, the host's Bond turns to each other Bond in turn (capture
# <tag>_p<k> in COOPA), then each guest turns to the host (capture <tag>_g<k> in its own folder).
# Usage: lookall.py <tag> <n copies>
import sys, os, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rig import attach, find_pid
from aimlib import look, bondpos
M = os.environ.get('GE_COOP_TEST_DIR', os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'mp-test'))).replace('\\', '/') + '/'
tag = sys.argv[1]
n = int(sys.argv[2])
cs = [attach(M + f, find_pid(M + f)) for f in ('COOPA', 'COOPB', 'COOPC', 'COOPD')[:n]]


def err(g, me, other):
    gp = g.u32(0x82F1FA98 + 4 * me)
    op = g.u32(0x82F1FA98 + 4 * other)
    x, y, z = bondpos(g, gp)
    ox, oy, oz = bondpos(g, op)
    lx, lz = look(g, gp)
    want = math.atan2(ox - x, oz - z)
    have = math.atan2(lx, lz)
    return math.degrees((want - have + 3 * math.pi) % (2 * math.pi) - math.pi), math.hypot(ox - x, oz - z)


def face(g, me, other):
    e0, _ = err(g, me, other)
    g.send('R=20000,0,3'); time.sleep(0.4)
    e1, _ = err(g, me, other)
    sign = -1 if ((e1 - e0 + 540) % 360 - 180) < 0 else 1
    for _ in range(100):
        e, d = err(g, me, other)
        if abs(e) < 2: break
        right = (e * sign) < 0
        mag = 26000 if abs(e) > 25 else (14000 if abs(e) > 6 else 9000)
        g.send('R=%d,0,%d' % (mag if right else -mag, 3 if abs(e) > 25 else 1)); time.sleep(0.12)
    return err(g, me, other)


for other in range(1, n):
    e, d = face(cs[0], 0, other)
    print('host faces player %d: error %.1f deg, %.0f away' % (other, e, d))
    time.sleep(0.4); cs[0].send('CAPTURE=%s_p%d' % (tag, other)); time.sleep(1.5)
for me in range(1, n):
    e, d = face(cs[me], me, 0)
    print('player %d faces the host: error %.1f deg, %.0f away' % (me, e, d))
    time.sleep(0.4); cs[me].send('CAPTURE=%s_g%d' % (tag, me)); time.sleep(1.5)
print('alive', [c.alive() for c in cs])
