# Co-op mission sweep on N running copies (host first, already in a co-op mission). For each stage: end the
# mission, load the next one through the lobby (ge_coop_net_stage + ge_coop_test_difficulty), then check
# every PC: Bonds' start spacing, each Bond can walk, guards match the host, objectives count, difficulty,
# memory. Usage: sweepn.py <tag> <stage[:difficulty],...> <host folder> <guest folder>...
import sys, os, time, math, ctypes, ctypes.wintypes as wt
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players

tag = sys.argv[1]
plan = []
for k, item in enumerate(sys.argv[2].split(',')):
    st, _, d = item.partition(':')
    plan.append((int(st), int(d) if d else k % 3))
folders = sys.argv[3:]
games = [attach(f, find_pid(f)) for f in folders]
h = games[0]
out = open(os.path.join(os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__))), 'sweepn_%s.txt' % tag), 'a')
psapi = ctypes.WinDLL('psapi')


class PMC(ctypes.Structure):
    _fields_ = [('cb', wt.DWORD), ('PageFaultCount', wt.DWORD), ('PeakWorkingSetSize', ctypes.c_size_t),
                ('WorkingSetSize', ctypes.c_size_t), ('QuotaPeakPagedPoolUsage', ctypes.c_size_t),
                ('QuotaPagedPoolUsage', ctypes.c_size_t), ('QuotaPeakNonPagedPoolUsage', ctypes.c_size_t),
                ('QuotaNonPagedPoolUsage', ctypes.c_size_t), ('PagefileUsage', ctypes.c_size_t),
                ('PeakPagefileUsage', ctypes.c_size_t)]


def mem_mb(g):
    c = PMC()
    c.cb = ctypes.sizeof(c)
    psapi.GetProcessMemoryInfo(wt.HANDLE(g.h), ctypes.byref(c), c.cb)
    return round(c.PagefileUsage / 1048576)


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


def at_stage(st):
    return all(g.u32(0x82423E00) == st for g in games)


for st, diff in plan:
    t0 = time.time()
    for g in games:
        g.send('CVAR=ge_coop_net_stage=%d' % st)
        g.send('CVAR=ge_coop_test_difficulty=%d' % diff)
    time.sleep(0.5)
    h.send('CVAR=ge_coop_test_end_level=true')
    time.sleep(4)
    for g in games:
        g.send('START')
    time.sleep(6)
    for g in games[1:]:
        g.send('READY')
    time.sleep(3)
    ok = False
    for i in range(8):
        if at_stage(st):
            ok = True
            break
        if h.u32(0x8272B35C) == 31:
            h.send('START')
        time.sleep(4)
    for i in range(20):
        if at_stage(st):
            ok = True
            break
        time.sleep(2)
    time.sleep(8)
    if not all(g.alive() for g in games):
        say('stage', st, 'EXITED', [g.alive() for g in games])
        break
    bh = bonds(h)
    gaps = [round(math.hypot(a[0] - b[0], a[2] - b[2])) for i, a in enumerate(bh) for b in bh[i + 1:] if a and b]
    gs = [guards(g) for g in games]
    cmp1 = [compare(gs[0], x) for x in gs[1:]]
    objs = [g.s32(0x82424BB8) for g in games]
    diffs = [g.u32(0x82F1E724) for g in games]
    # walk test: each PC moves its own Bond forward, back, then turned 90 deg forward (best of the three)
    moved = [0] * len(games)
    for cmd in ('SUP', 'SDOWN', 'TURN', 'SUP'):
        if cmd == 'TURN':
            for _ in range(5):
                for g in games:
                    g.send('R=26000,0,4')
                time.sleep(0.15)
            time.sleep(0.5)
            continue
        before = [bonds(g) for g in games]
        for _ in range(8):
            for g in games:
                g.send(cmd)
            time.sleep(0.03)
        time.sleep(2.0)
        for k, (g, b0) in enumerate(zip(games, before)):
            i = own(g)
            b1 = bonds(g)
            if 0 <= i < len(b1) and b1[i] and b0[i]:
                moved[k] = max(moved[k], round(math.hypot(b1[i][0] - b0[i][0], b1[i][2] - b0[i][2])))
    time.sleep(1)
    gs2 = [guards(g) for g in games]
    cmp2 = [compare(gs2[0], x) for x in gs2[1:]]
    say('stage %d diff %d: loaded %s in %ds; Bond gaps %s; walked %s; guards %s unmatched/worst %s, later %s %s; '
        'objective max index %s; difficulty %s; MB %s' % (
            st, diff, ok, time.time() - t0, gaps, moved, [len(x) for x in gs], cmp1, [len(x) for x in gs2], cmp2,
            objs, diffs, [mem_mb(g) for g in games]))
    for k, g in enumerate(games):
        g.send('CAPTURE=%s_%d_%d' % (tag, st, k))
    time.sleep(1)
say('done; alive', [g.alive() for g in games])
