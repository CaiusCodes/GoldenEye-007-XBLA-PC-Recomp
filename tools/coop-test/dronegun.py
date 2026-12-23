# Drone guns with both Bonds near: does the gun look the same on both PCs, and who does it hit?
# Start with: NET_STAGE=37 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true   (Jungle; Aztec 28)
# Usage: dronegun.py <mp-test dir> [guns] [seconds per step] [shots dir or -] [guns by their prop, hex]
# For each gun two pads it can aim at: both Bonds there, swapped, one alone, one down. Printed: the angle between the gun on the
# two PCs (median, worst 5 %, share of the time under 5 degrees), whether it fires on both, and the hits each Bond took.
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *
SH = sys.argv[4] if len(sys.argv) > 4 and sys.argv[4] != '-' else None
P = Pair(sys.argv[1], SH, 'drone'); h, g = P.h, P.g; X = (h, g)
mx = int(sys.argv[2]) if len(sys.argv) > 2 else 3; secs = float(sys.argv[3]) if len(sys.argv) > 3 else 12
for x in X: x.send('CVAR=ge_coop_test_god=true')
time.sleep(1)
def guns(x):
    out, q, n = {}, x.u32(0x82F3038C), 0
    while q and n < 3000:
        o = x.u32(q + 8)
        if x.u8(q) == 1 and o and x.u8(o + 3) == 13: out[q] = (o, [x.f32(o + 88 + 4 * k) for k in range(3)])
        q, n = x.u32(q + 40), n + 1
    return out
G, B = guns(h), guns(g)
def bear(x, o, i):
    p = bondpos(x, i); return math.degrees(math.atan2(p[0] - x.f32(o + 88), p[2] - x.f32(o + 96))) % 360
def apart(a, b): return abs((a - b + 180) % 360 - 180)
def settle(limit=30):
    """After a warp the other PC's copy of that Bond glides to the place, 1400 units a second: wait until both PCs agree."""
    t0 = time.time()
    while time.time() - t0 < limit and max(math.dist(bondpos(h, i), bondpos(g, i)) for i in (0, 1)) > 80: time.sleep(.1)
    time.sleep(2.5); return time.time() - t0 < limit
hits = lambda: [len(P.log_lines(c, 'bond damage', 100000)) for c in ('COOPA', 'COOPB')]
total = []
ONLY = [int(a, 16) for a in sys.argv[5:]]
def state(x, p, o):
    t = lambda i: x.u32(x.u32(player(x, i) + 428) + 24)
    return 'flags %08X %08X state %08X turn %.0f fires %d saw him %d ago, from its tile %08X | host at %s tile %08X, guest at %s tile %08X' % (x.u32(o + 8), x.u32(o + 12), x.u32(o), math.degrees(x.f32(o + 144)), x.u32(o + 208),
        x.s32(0x82F1E718) - x.s32(o + 184), x.u32(p + 24), [round(v) for v in bondpos(x, 0)], t(0), [round(v) for v in bondpos(x, 1)], t(1))
def look(p, what):
    o, q = G[p][0], B[p][0]; t0 = time.time(); d = []; fire = [0, 0, 0]; at = [[0, 0], [0, 0]]; a = hits(); turned = [set(), set()]
    while time.time() - t0 < secs:
        y = [math.degrees(x.f32(k + 144)) for x, k in ((h, o), (g, q))]; f = [x.u32(k + 208) != 0 for x, k in ((h, o), (g, q))]
        d.append(apart(*y)); fire[0] += f[0]; fire[1] += f[1]; fire[2] += f[0] == f[1]
        for k in (0, 1):
            turned[k].add(round(y[k], 1))
            if f[k]: b = [apart(y[k], bear(X[k], (o, q)[k], i)) for i in (0, 1)]; at[k][b[1] < b[0]] += 1
        time.sleep(.02)
    b = hits(); n = len(d); s = sorted(d); total.extend(d)
    print('   %-18s apart %5.1f (worst 5%%: %5.1f), under 5 degrees %3d%% | fires host %3d%% guest %3d%% same %3d%% | on the host\'s PC at host/guest %s, on the guest\'s %s | turns %d %d | hits host %d guest %d' % (
        what, s[n // 2], s[int(n * .95)], 100 * sum(v < 5 for v in d) // n, 100 * fire[0] // n, 100 * fire[1] // n, 100 * fire[2] // n, at[0], at[1], len(turned[0]), len(turned[1]), b[0] - a[0], b[1] - a[1]), flush=True)
    if s[n // 2] > 5:
        for c, x, k in (('host', h, o), ('guest', g, q)): print('      on the %s: %s' % (c, state(x, p, k)), flush=True)
print('%d drone guns on the host, %d on the guest' % (len(G), len(B)))
done = 0
for p, (o, pos) in G.items():
    if done >= mx or p not in B: continue
    if ONLY and p not in ONLY: continue
    if h.u8(o + 2) & 0x80: continue
    good = []
    for d, pad, *_ in pads_near(h, pos[0], pos[2], 150, 1000, pos[1], 450)[:14]:
        if len(good) == 0 and pad != 0: warp(g, 0)
        warp(h, pad); time.sleep(2.2); t0 = time.time(); seen = n = 0   # it keeps firing 2 s at where it last saw him on his way
        while time.time() - t0 < 1.5: seen += h.u32(o + 208) != 0; n += 1; time.sleep(.02)
        if seen > .9 * n: good.append((bear(h, o, 0), round(d), pad))
        if len(good) >= 4: break
    good.sort(); print('gun %08X at %s: aims at pads (bearing, away, pad) %s' % (p, [round(v) for v in pos], [(round(b), d, k) for b, d, k in good]), flush=True)
    if not good: continue
    done += 1; near, far = good[0][2], good[-1][2]
    warp(h, near); warp(g, far); settle(); look(p, 'both')
    if done == 1 and SH: P.shot('gun%d' % done)
    warp(h, far); warp(g, near); settle(); look(p, 'both, swapped')
    warp(h, 0); settle(); look(p, 'guest alone')
    warp(g, 0); warp(h, near); settle(); look(p, 'host alone')
s = sorted(total)
if s: print('END apart: median %.1f, worst 5%% %.1f, under 5 degrees %d%% of %d looks' % (s[len(s) // 2], s[int(len(s) * .95)], 100 * sum(v < 5 for v in s) // len(s), len(s)))
print('targets:', P.log_lines('COOPA', 'drone gun', 14)); print('alive', [bool(x.u32(0x82423E00)) for x in X])
