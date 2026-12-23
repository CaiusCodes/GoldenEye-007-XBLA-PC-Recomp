# Does a Bond who touches nothing stay where he is? driftwatch.py <mp-test dir> [rounds] [pad]   (Dam: NET_STAGE=33)
# Each round one copy's Bond is put on a pad and left alone for 9 s; every step he makes is printed with the nearest
# guard on his own PC and on the other one, and the push from being shot (player+652/+660: the game adds 2.0 along the
# bullet's way, once per damage flash, and it fades by 1/15 a tick; more than 2.0 = counted twice).
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *
P = Pair(sys.argv[1], None, 'drift'); X = (P.h, P.g); N = ('host', 'guest')
rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 6; PAD = int(sys.argv[3]) if len(sys.argv) > 3 else 60
for x in X: x.send('CVAR=ge_coop_test_god=true')
time.sleep(1)
def guards(x, at, r=400):
    out, q, n = [], x.u32(0x82F3038C), 0
    while q and n < 3000:
        if x.u8(q) == 3 and x.u32(q + 8):
            p = [x.f32(q + 12 + 4 * k) for k in range(3)]; d = math.hypot(p[0] - at[0], p[2] - at[2])
            if 1 < d < r and abs(p[1] - at[1]) < 260: out.append((round(d), hex(q), [round(v) for v in p], 'act %d' % x.u8(x.u32(q + 8) + 7)))
        q, n = x.u32(q + 40), n + 1
    return sorted(out)[:2]
moved = [0, 0]; done = [0, 0]; peaks = [[], []]
for r in range(rounds):
    for i, x in enumerate(X):
        warp(x, PAD); t0 = time.time(); start = last = bondpos(x, i); steps = []; push = []; was = 0.0
        while time.time() - t0 < 9:
            at = bondpos(x, i); b = player(x, i); v = math.hypot(x.f32(b + 652), x.f32(b + 660))
            if v > was + .05: push.append((round(time.time() - t0, 2), round(v, 2)))
            was = v
            if math.dist(at, last) > 1.5:
                steps.append((round(time.time() - t0, 2), [round(v) for v in at], 'by %.1f' % math.dist(at, last), 'here', guards(x, at), 'other PC', guards(X[1 - i], at)[:1])); last = at
            time.sleep(.004)
        flat = math.hypot(last[0] - start[0], last[2] - start[2]); done[i] += 1; moved[i] += flat > 5
        print(r, N[i], 'start', [round(v) for v in start], 'end', [round(v) for v in last], 'moved %.0f' % flat, 'in', len(steps), 'steps', 'pushes (s, strength)', push, flush=True); peaks[i] += [p for _, p in push]
        for s in steps[:1] if flat > 5 else []: print('     ', *s)
        warp(x, 109); time.sleep(.5)
print('PUSHES host', sorted(peaks[0]), 'guest', sorted(peaks[1]))
print('END moved: host %d of %d, guest %d of %d' % (moved[0], done[0], moved[1], done[1]))
