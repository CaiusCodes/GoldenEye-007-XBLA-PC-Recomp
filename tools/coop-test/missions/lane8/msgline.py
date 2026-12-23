# msgline.py <T> <M> <R> <tag> [0|1]: the message line's queue on both PCs while the host (0) or the guest (1) picks up ammo crates and guns one after another (running match)
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
import q1lib as q1
wait_fp(P); settle(P)
def lines(x): b = x.read(0x82F1F480, 1010); return [b[202 * i:202 * i + 200].decode('utf-16-be', 'replace').split('\0')[0].strip() for i in range(5)]
def q(x): return x.s32(0x82F1F958), x.s32(0x82F1F95C), [x.s32(player(x, i) + 4740) for i in (0, 1)]
on = [True]
def watch(x, n):
    last = None
    while on[0]:
        try: i, c, t = q(x); l = lines(x)
        except Exception: continue
        shown = l[i] if 0 <= i < 5 else '?'; k = (i, c, tuple(l), t[X.index(x)] >= 0)
        if k != last: say('  %s PC: line %d count %d ticks %s shows %r | lines %s' % (n, i, c, t, shown if k[3] else '', l)); last = k
        time.sleep(0.004)
print('now', q(h), lines(h), '|', q(g), lines(g))
for x, n in ((h, 'host'), (g, 'guest')): threading.Thread(target=watch, args=(x, n), daemon=True).start()
WHO = int(sys.argv[5]) if len(sys.argv) > 5 else 1   # 0 = the host picks up, 1 = the guest
x = X[WHO]
def left(typ): return [q for q in q1.props(x, typ) if q[1] == 4 or typ == 20]
for typ in (20, 8, 7, 21):
    for p in left(typ)[:4 if typ != 7 else 2]:
        pads = near_pads(x, p[5], 0, 400, dy=200, n=1)
        if not pads: continue
        up(); warp(x, pads[0], face=(p[5][0], p[5][2])); time.sleep(0.5); go(WHO, [(p[5][0], p[5][2])], near=15, secs=4, done=lambda: not any(r[0] == p[0] for r in left(typ))); time.sleep(0.3)
        say(NAME[WHO], 'at the pickup type %d model %d' % (typ, p[4]), 'taken', not any(r[0] == p[0] for r in left(typ))); P.shot('msg%08X' % p[0]); time.sleep(3)
on[0] = False
