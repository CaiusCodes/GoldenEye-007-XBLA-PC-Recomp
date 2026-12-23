# Co-op under test network conditions, on N running copies (host first, in a co-op mission, god mode on).
# For each condition: every copy holds/drops what it sends (ge_coop_test_rtt_ms/jitter_ms/loss_pct or an
# outage), the guests shoot guards, the host clones guards, every Bond walks; then the PCs are compared once
# the network is quiet again: guards (unmatched, worst distance), living guards, each Bond on its own PC
# against the host's view of it, and every copy still running.
# Usage: netcond.py <tag> <conditions> <host folder> <guest folder>...
#   conditions: comma list of rtt[/jitter[/loss]] or out<ms>@<copy> (outage on one copy), e.g. 0,50,100/40,50/0/3,out5000@1
import sys, os, time, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players

tag = sys.argv[1]
conds = sys.argv[2].split(',')
folders = sys.argv[3:]
games = [attach(f, find_pid(f)) for f in folders]
h = games[0]
out = open(os.path.join(os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__))), 'netcond_%s.txt' % tag), 'a')
HOLD = int(os.environ.get('HOLD', '40'))


def say(*a):
    s = ' '.join(str(x) for x in a)
    print(s, flush=True)
    out.write(s + '\n')
    out.flush()


def bonds(m):
    res = []
    for p in players(m):
        if p:
            pr = m.u32(p + 428)
            res.append(tuple(m.f32(pr + o) for o in (12, 16, 20)) if pr else None)
        else:
            res.append(None)
    return res


def own(m):
    for i, p in enumerate(players(m)):
        if p and m.s32(p + 8528) >= 0:
            return i
    return -1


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
    worst = 0
    for body, p, act in a:
        best, bd = None, 1e9
        for i, (b2, p2, act2) in enumerate(b):
            if i in used or b2 != body:
                continue
            d = math.dist(p, p2)
            if d < bd:
                bd, best = d, i
        if best is None or bd > 60:
            odd += 1
        else:
            used.add(best)
            worst = max(worst, bd)
    return odd, round(worst)


def living(gs):
    return sum(1 for b, p, a in gs if a not in (4, 5))


def setall(rtt, jit, loss):
    for g in games:
        g.send('CVAR=ge_coop_test_rtt_ms=%d' % rtt, 'CVAR=ge_coop_test_jitter_ms=%d' % jit,
               'CVAR=ge_coop_test_loss_pct=%d' % loss)


for c in conds:
    if not all(g.alive() for g in games):
        say('a copy exited before', c, [g.alive() for g in games])
        break
    outage = None
    if c.startswith('out'):
        ms, _, who = c[3:].partition('@')
        outage = (int(ms), int(who))
        rtt = jit = loss = 0
    else:
        parts = [int(x) for x in c.split('/')] + [0, 0]
        rtt, jit, loss = parts[0], parts[1], parts[2]
    setall(rtt, jit, loss)
    if outage:
        games[outage[1]].send('CVAR=ge_coop_test_outage_ms=%d' % outage[0])
    t0 = time.time()
    k = 0
    gaps = []
    while time.time() - t0 < HOLD:
        for g in games[1:]:
            g.send('CVAR=ge_coop_test_hit=1')
        if k % 3 == 0:
            h.send('CVAR=ge_coop_test_spawn=1')
        if k == 3:
            for g in games:
                for _ in range(6):
                    g.send('SUP')
                    time.sleep(0.02)
        if k == 5:
            for g in games:
                for _ in range(6):
                    g.send('SDOWN')
                    time.sleep(0.02)
        # while it runs: the worst guard gap host vs guests (lag shows here)
        gs = [guards(g) for g in games]
        gaps.append(max([compare(gs[0], x)[1] for x in gs[1:]] or [0]))
        k += 1
        time.sleep(5)
    setall(0, 0, 0)
    time.sleep(4)  # quiet: held packets out, the PCs catch up
    gs = [guards(g) for g in games]
    cmp1 = [compare(gs[0], x) for x in gs[1:]]
    hb = bonds(h)
    bond_err = []
    for g in games[1:]:
        i = own(g)
        mine = bonds(g)
        if 0 <= i < len(mine) and i < len(hb) and mine[i] and hb[i]:
            bond_err.append(round(math.hypot(mine[i][0] - hb[i][0], mine[i][2] - hb[i][2])))
        else:
            bond_err.append(-1)
    say('%s: during play worst guard gap %s; after: guards %s, living %s, unmatched/worst %s; guest Bond vs host '
        'view %s; alive %s' % (c, max(gaps) if gaps else -1, [len(x) for x in gs], [living(x) for x in gs], cmp1,
                                bond_err, [g.alive() for g in games]))
say('done', [g.alive() for g in games])
