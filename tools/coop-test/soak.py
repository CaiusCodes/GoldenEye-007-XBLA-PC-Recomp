# Soak test on running copies (host first): guests shoot guards (test hits), the host clones guards,
# every 30 s the guards are compared on every PC. Usage: soak.py <seconds> <host folder> <guest folder>...
import sys, os, time, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid

secs = int(sys.argv[1])
folders = sys.argv[2:]
games = [attach(f, find_pid(f)) for f in folders]
out = open(os.path.join(os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__))), 'soak.txt'), 'a')


def say(*a):
    s = ' '.join(str(x) for x in a)
    print(s, flush=True)
    out.write(s + '\n')
    out.flush()


def guards(m):
    res = []
    prop = m.u32(0x82F3038C)
    n = 0
    while prop and n < 3000:
        if m.u8(prop) == 3:
            c = m.u32(prop + 8)
            if c:
                res.append((m.u8(c + 15), tuple(m.f32(prop + o) for o in (12, 16, 20)), m.u8(c + 7)))
        prop = m.u32(prop + 40)
        n += 1
    return res


def compare(a, b):
    used = set()
    odd = 0
    for body, p, act in a:
        best, bd = None, 1e9
        for i, (b2, p2, act2) in enumerate(b):
            if i in used or b2 != body:
                continue
            d = math.dist(p, p2)
            if d < bd:
                bd, best = d, i
        if best is None or bd > 80:
            odd += 1
        else:
            used.add(best)
    return odd


t0 = time.time()
k = 0
while time.time() - t0 < secs:
    if not all(g.alive() for g in games):
        say('t+%d: a copy exited: %s' % (time.time() - t0, [g.alive() for g in games]))
        break
    for g in games[1:]:
        g.send('CVAR=ge_coop_test_hit=1')
    if k % 3 == 0:
        games[0].send('CVAR=ge_coop_test_spawn=1')
    if k % 3 == 2:
        gs = [guards(g) for g in games]
        say('t+%d: guards %s, living %s, unmatched vs host %s' % (
            time.time() - t0, [len(x) for x in gs], [sum(1 for b, p, a in x if a not in (4, 5)) for x in gs],
            [compare(gs[0], x) for x in gs[1:]]))
    k += 1
    time.sleep(10)
say('done; alive', [g.alive() for g in games])
