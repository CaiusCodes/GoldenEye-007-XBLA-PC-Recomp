# Hats shot off guards: where do they lie on each PC? hats.py <mp-test dir> [hats] [near]   near: the shooter stands before the guard first, who is on his screen then
# Start with: NET_STAGE=26 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true   (Frigate)
# The host and the guest shoot in turn (ge_coop_test_hit_hat: the hat of the nearest guard who wears one, as a bullet would).
# Printed per hat: who shot, how far apart it lies on the two PCs once it is still, and how long it was in the air on each.
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *
P = Pair(sys.argv[1], None, 'hats'); X = (P.h, P.g); NEAR = 'near' in sys.argv; want = int(sys.argv[2]) if len(sys.argv) > 2 else 12
for x in X: x.send('CVAR=ge_coop_test_god=true')
for x in X: x.send('CVAR=ge_coop_test_hit_hat=true')
time.sleep(1)
def worn(x):
    out, q, n = {}, x.u32(0x82F3038C), 0
    while q and n < 3000:
        c = x.u32(q + 8)
        if x.u8(q) == 3 and c and x.u8(c + 7) not in (4, 5) and x.u32(c + 472): out[q] = x.u32(c + 472)
        q, n = x.u32(q + 40), n + 1
    return out
def place(x, hat): return tuple(x.f32(hat + 12 + 4 * k) for k in range(3))
def onscreen(x, hat): return bool(x.u8(hat + 1) & 2)
def loose(x, hat): return x.u32(hat + 32) == 0
res = []; tries = 0
print('guards with a hat: host %d, guest %d' % (len(worn(X[0])), len(worn(X[1]))))
while len(res) < want and tries < want * 3:
    i = tries % 2; tries += 1
    if NEAR:
        for q in list(worn(X[0]))[tries % 5:]:
            at = place(X[0], q); pads = pads_near(X[0], at[0], at[2], 120, 450, at[1], 150)
            if pads: warp(X[i], pads[0][1], face=(at[0], at[2])); time.sleep(1); break
    before = [worn(x) for x in X]; seen = [{q: onscreen(x, b[q]) for q in b} for x, b in zip(X, before)]; X[i].send('CVAR=ge_coop_test_hit=1'); t0 = time.time(); off = None
    while time.time() - t0 < 3 and off is None:
        now = worn(X[0]); off = next((q for q in before[0] if q not in now and loose(X[0], before[0][q])), None); time.sleep(.02)
    if off is None: continue
    hat = [before[k].get(off) for k in (0, 1)]
    if hat[1] is None: print('guard %08X has no hat on the guest' % off); continue
    last = [None, None]; still = [0, 0]; t0 = time.time(); air = [0, 0]
    while time.time() - t0 < 8:
        for k, x in enumerate(X):
            at = place(x, hat[k])
            if last[k] is None or math.dist(at, last[k]) > .5: last[k] = at; still[k] = time.time(); air[k] = still[k] - t0
        if min(time.time() - s for s in still) > 1.5 and loose(X[1], hat[1]): break
        time.sleep(.02)
    d = math.dist(last[0], last[1]); res.append(d)
    print('hat %2d shot by the %s: apart %5.1f | host %s guest %s | in the air %.1f %.1f s | the guard on screen: host %s guest %s' % (len(res), ('host', 'guest')[i], d, [round(v) for v in last[0]], [round(v) for v in last[1]], air[0], air[1], seen[0].get(off), seen[1].get(off)), flush=True)
print('END hats %d: apart median %.0f, most %.0f' % (len(res), sorted(res)[len(res) // 2] if res else -1, max(res) if res else -1), 'all', [round(v) for v in res])
for c in ('COOPA', 'COOPB'): print(c, P.log_lines(c, 'hat 8', 8))
