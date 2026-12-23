"""Where a Bond comes back: respawnbeside.py <test folder> [places] [seed]   (a running co-op match of two)

The living teammate is put on random level pads; the other Bond is killed on his own PC, presses START, and then walks.
Printed for each: how far from the teammate he is back, his height against the teammate's, that both PCs have him there,
how far he can walk, and the log's line about the place."""
import glob, math, os, random, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rig import attach, find_pid
from objlib import bondpos, player, warp, PADS

h, g = [attach(os.path.join(sys.argv[1], f), find_pid(os.path.join(sys.argv[1], f))) for f in ('COOPA', 'COOPB')]
X, PLACES = (h, g), int(sys.argv[2]) if len(sys.argv) > 2 else 8
random.seed(int(sys.argv[3]) if len(sys.argv) > 3 else 1)


def dead(i):
    p = X[i].u32(player(X[i], i) + 480) if player(X[i], i) else 1
    return p != 0


def logline(i):
    f = max(glob.glob(os.path.join(sys.argv[1], 'COOP' + 'AB'[i], 'logs', '*.log')), key=os.path.getmtime)
    l = [x for x in open(f, encoding='utf-8', errors='replace') if 'respawns ' in x]
    return re.sub(r'.*GECOOP ', '', l[-1]).strip()[:150] if l else ''


n = 0
while h.u32(PADS) and h.u32(h.u32(PADS) + 44 * n + 36):
    n += 1
print('pads', n)
near = far = stuck = 0
for k in range(PLACES):
    mate, who = k % 2, 1 - k % 2
    x, y = X[mate], X[who]
    pad = random.choice([q for q in range(n) if h.u32(h.u32(PADS) + 44 * q + 40)])
    x.send('CVAR=ge_coop_test_god=true')
    warp(x, pad)
    t = time.time()
    while time.time() - t < 25 and math.dist(bondpos(h, mate), bondpos(g, mate)) > 60:
        time.sleep(.3)
    y.send('CVAR=ge_coop_test_god=false')
    time.sleep(.3)
    for _ in range(6):
        if dead(who):
            break
        y.send('HARM=2')
        time.sleep(1)
    died = dead(who)
    time.sleep(4)
    for _ in range(8):
        if not dead(who):
            break
        y.send('START')
        time.sleep(1.2)
    y.send('CVAR=ge_coop_test_god=true')
    time.sleep(1)
    m, a, b = bondpos(x, mate), bondpos(y, who), bondpos(x, who)
    d = math.hypot(a[0] - m[0], a[2] - m[2])
    best = 0
    for s in ('L=0,32767,30', 'L=0,-32767,30', 'L=32767,0,30', 'L=-32767,0,30'):
        q = bondpos(y, who)
        y.send(s)
        time.sleep(.9)
        e = bondpos(y, who)
        best = max(best, math.hypot(e[0] - q[0], e[2] - q[2]))
    near, far, stuck = near + (d < 700), far + (d >= 700), stuck + (best < 20)
    print('mate %d on pad %4d %s: %s back %5.0f away, height %+4.0f, PCs apart %3.0f, walks %3.0f | %s' % (
        mate, pad, [round(v) for v in m], 'NEVER DIED' if not died else 'down' if dead(who) else 'up  ', d, a[1] - m[1], math.hypot(a[0] - b[0], a[2] - b[2]),
        best, logline(who)), flush=True)
    if h.u32(0x8272B35C) != 12:
        print('the mission is over')
        break
print('beside %d, far %d, stuck %d, alive %s' % (near, far, stuck, [h.alive(), g.alive()]))
