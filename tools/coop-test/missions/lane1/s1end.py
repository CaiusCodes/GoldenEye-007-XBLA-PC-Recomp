# Surface 1 on Agent (dish + vent only): fast way to the ending scene, then what the Bonds' chrs do in it
import sys, os
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
boot(P)
N = Nav(h)
DISH = (2621, 730, -11167); VENT = (6830, 299, -5441)
warp(h, 283); N.go(h, 0, (2527, 675, -11169), near=25, secs=20)
face(h, 0, DISH); press(h, 'A', 1.5); P.report('dish by the host'); warp(h, 1)
who = sys.argv[5] if len(sys.argv) > 5 else 'guest'
g.send('CVAR=ge_coop_test_hit=6'); time.sleep(7); die_and_respawn(P, 1, 'guest'); stats(P)
x, i = (g, 1) if who == 'guest' else (h, 0)
warp(x, 47); hold(x, i, 5, 'Y')
for q in [q for q in props(x, 3) if q[4] == 63 and math.hypot(q[5][0] - 6825, q[5][2] + 5441) < 400]:
    n = 0
    while not destroyed(x, q[2]) and n < 8:
        face(x, i, (q[5][0], q[5][1] + 2, q[5][2]), tol=0.6); x.send('FIRE=1'); n += 1; time.sleep(0.6)
face(x, i, VENT); press(x, 'A', 0.1); drive(x, 60, ly=32767)
def bondchr(y, k):
    pr = y.u32(player(y, k) + 428); c = y.u32(pr + 8)
    ap = y.u32(c + 0x104) if c else 0
    off = y.u32(c + 0x108) >> 16 if c else 0
    # which list
    name = None; tb = y.u32(0x82F303B4); best = None
    for j in range(300):
        a, idn = y.u32(tb + 8 * j), y.u32(tb + 8 * j + 4)
        if not a: break
        if a == ap: name = idn
    return 'prop %08X type %d pflags %02X chr %08X num %d act %d list %08X(%s) off %04X pos %s fade %08X vis %s' % (
        pr, y.u8(pr), y.u8(pr + 1), c, (y.u32(c) >> 16) if c else 0, y.u8(c + 7) if c else 0, ap, hex(name) if name else None, off,
        [round(y.f32(pr + 12 + 4 * j)) for j in range(3)], y.u32(player(y, k) + 1320), y.u32(c + 0x14) if c else 0)
sys.path.insert(0, sys.argv[1])
from poke import Poker
pk = {h: Poker(h), g: Poker(g)} if os.environ.get('UNHIDE') else {}
done = set()
t0 = time.time(); n = 0
while time.time() - t0 < 40:
    for y, k in ((h, 0), (g, 1)):
        if pk and y.u32(CAM) == 7 and k not in done:
            c = y.u32(y.u32(player(y, k) + 428) + 8); f = y.u32(c + 0x14)
            if f & 0x400: pk[y].w32(c + 0x14, f & ~0x400); done.add(k); print('unhid player', k, 'at %.1f' % (time.time() - t0))
    if pk:
        if h.u32(MENU) == 13 and g.u32(MENU) == 13: print('both at the debrief at %.1f' % (time.time() - t0)); break
        if h.u32(CAM) == 7:
            n += 1
            P.shot('scene%02d' % n); print('%.1f %s' % (time.time() - t0, state(P))); time.sleep(0.6)
    elif h.u32(MENU) == 13 or g.u32(MENU) == 13: break
    elif h.u32(CAM) == 7 or g.u32(CAM) == 7 or n == 0:
        print('%.1f %s' % (time.time() - t0, state(P)))
        for y, nm in ((h, 'host '), (g, 'guest')):
            try:
                for k in (0, 1): print('   %s player %d %s' % (nm, k, bondchr(y, k)))
            except TypeError: break
            print('   cur player', y.u32(0x82F1FC70), 'fade frac', [round(y.f32(player(y, k) + 1316 + 4 * j), 2) for k in (0, 1) for j in range(6)])
        n += 1
        P.shot('scene%d' % n)
        time.sleep(4)
    time.sleep(0.2)
for k in range(60):          # no button: the scene has to end by itself
    if h.u32(MENU) == 13 and g.u32(MENU) == 13: print('both at the debrief by themselves at %.1f' % (time.time() - t0)); break
    time.sleep(1)
else: print('NOT at the debrief by themselves after %.0f s: %s' % (time.time() - t0, state(P)))
time.sleep(4); P.shot('debrief'); print('killed in action word host %s guest %s' % (h.u32(KIA), g.u32(KIA))); stats(P)
for c in ('COOPA', 'COOPB'): print(c, [l[12:24] + l.split('GECOOP')[-1][:110] for l in grep(P, c, 'respawns |mission over|debrief: mission|statistics shown|closing scene', 8)])
