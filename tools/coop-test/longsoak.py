# Long co-op soak on N running copies (host first, in a co-op mission, god mode on): for <minutes>, cycle
# through missions (end -> lobby -> next, as sweepn.py does), playing each for <per> seconds: guests shoot
# guards, the host clones guards, the Bonds walk. Every 30 s: guards compared on every PC, memory per copy.
# At each mission change: the copies' frame stats and network counters from their logs.
# Usage: longsoak.py <tag> <minutes> <per seconds> <stage,stage,...> <host folder> <guest folder>...
import sys, os, time, math, glob, re, ctypes, ctypes.wintypes as wt
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players

tag, minutes, per = sys.argv[1], float(sys.argv[2]), int(sys.argv[3])
stages = [int(x) for x in sys.argv[4].split(',')]
folders = sys.argv[5:]
games = [attach(f, find_pid(f)) for f in folders]
h = games[0]
res_dir = os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__)))
out = open(os.path.join(res_dir, 'longsoak_%s.txt' % tag), 'a')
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


def guards(m):
    res = []
    prop = m.u32(0x82F3038C)
    n = 0
    while prop and n < 3000:
        if m.u8(prop) == 3:
            c = m.u32(prop + 8)
            if c:
                res.append((m.u8(c + 15), tuple(m.f32(prop + o) for o in (12, 16, 20))))
        prop = m.u32(prop + 40)
        n += 1
    return res


def unmatched(a, b):
    used = set()
    odd = 0
    for body, p in a:
        best, bd = None, 1e9
        for i, (b2, p2) in enumerate(b):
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


def log_of(folder):
    return sorted(glob.glob(os.path.join(folder, 'logs', '*.log')), key=os.path.getmtime)[-1]


def log_stats(folder):
    text = open(log_of(folder), encoding='utf-8', errors='replace').read()
    mins = re.findall(r'ge minute: ([\d.]+) fps; (\d+) frames over 25 ms \((\d+) over 100 ms\); worst (\d+) ms', text)
    net = re.findall(r'GECOOP net: (\d+) sent, (\d+) received', text)
    crash = 'Game crashed' in text
    return mins[-1] if mins else None, net[-1] if net else None, crash, len(mins)


def load(st):
    for g in games:
        g.send('CVAR=ge_coop_net_stage=%d' % st)
    time.sleep(0.5)
    h.send('CVAR=ge_coop_test_end_level=true')
    time.sleep(4)
    for g in games:
        g.send('START')
    time.sleep(6)
    for g in games[1:]:
        g.send('READY')
    time.sleep(3)
    for i in range(30):
        if all(g.u32(0x82423E00) == st for g in games):
            return True
        if h.u32(0x8272B35C) == 31 and i % 2 == 0:
            h.send('START')
        time.sleep(2)
    return False


t_end = time.time() + minutes * 60
k = 0
while time.time() < t_end:
    st = stages[k % len(stages)]
    k += 1
    ok = load(st)
    time.sleep(6)
    say('[%s] mission %d (stage %d) loaded %s; memory MB %s' % (time.strftime('%H:%M:%S'), k, st, ok,
                                                                 [mem_mb(g) for g in games]))
    if not ok or not all(g.alive() for g in games):
        say('  stopped: load failed or a copy exited')
        break
    t0 = time.time()
    j = 0
    while time.time() - t0 < per and time.time() < t_end:
        for g in games[1:]:
            g.send('CVAR=ge_coop_test_hit=1')
        if j % 3 == 0:
            h.send('CVAR=ge_coop_test_spawn=1')
        cmd = ('SUP', 'SDOWN')[j % 2]
        for g in games:
            for _ in range(5):
                g.send(cmd)
                time.sleep(0.02)
        if j % 3 == 2:
            gs = [guards(g) for g in games]
            say('  t+%d: guards %s, unmatched vs host %s, memory %s' % (
                time.time() - t0, [len(x) for x in gs], [unmatched(gs[0], x) for x in gs[1:]],
                [mem_mb(g) for g in games]))
        j += 1
        time.sleep(10)
    for f in folders:
        m, net, crash, n = log_stats(f)
        say('  %s: last minute %s, net %s, crashed %s' % (os.path.basename(f), m, net, crash))
say('done; alive', [g.alive() for g in games], 'memory', [mem_mb(g) for g in games])
