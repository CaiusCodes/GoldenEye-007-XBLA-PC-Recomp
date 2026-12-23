# N players in one mission: all walk, look and shoot at once; compared on every PC; the last one's program is stopped
# mid-mission; the rest play on; the mission ends for all. t40.py T M R tag <n> <minutes> [quit 1|0] [end 1|0]
import sys, threading, random, subprocess, os, re, glob
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from w6lib import *
from rig import attach, find_pid
M, S, tag, N, mins = sys.argv[2].rstrip('/') + '/', sys.argv[3], sys.argv[4], int(sys.argv[5]), float(sys.argv[6])
quit_, end_ = [(sys.argv[k] != '0') if len(sys.argv) > k else True for k in (7, 8)]
names = ['COOP' + 'ABCD'[k] for k in range(N)]
pids = [find_pid(M + c) for c in names]
G = [attach(M + c, p) for c, p in zip(names, pids)]
h = G[0]


def lines(k, pat):
    f = sorted(glob.glob(M + names[k] + '/logs/*.log'), key=os.path.getmtime)[-1]
    return [l.rstrip() for l in open(f, encoding='utf-8', errors='replace') if pat in l]


def mem(pid):
    r = subprocess.run(['powershell', '-NoProfile', '-Command', '$p=Get-Process -Id %d; "{0} {1} {2}" -f [int]($p.PrivateMemorySize64/1MB),[int]($p.WorkingSet64/1MB),$p.HandleCount' % pid], capture_output=True, text=True)
    return r.stdout.strip()


def shot(what, who):
    for k in who:
        subprocess.run([sys.executable, '-I', S + '/winshot.py', str(pids[k]), '%s/%s_%s_%d.png' % (S, tag, what, k)], capture_output=True)


def bondp(x, j):
    p = x.u32(0x82F1FA98 + 4 * j)
    q = x.u32(p + 428) if p else 0
    return tuple(round(x.f32(q + o)) for o in (12, 16, 20)) if q else None


def compare(live):
    ref = [bondp(G[j], j) for j in range(N)]
    out = []
    for k in live:
        row = [None if ref[j] is None or bondp(G[k], j) is None else round(math.dist(ref[j], bondp(G[k], j))) for j in live]
        ga = [(c, pos) for prop, c, pos, act in chrs(h) if act not in (4, 5)]
        gb = [pos for prop, c, pos, act in chrs(G[k]) if act not in (4, 5)]
        far = sum(1 for c, p in ga if not gb or min(math.dist(p, q) for q in gb) > 120)
        out.append('PC%d Bonds off by %s, guards %d (host %d), %d not within 120' % (k, row, len(gb), len(ga), far))
    return out


stop = threading.Event()
fired = [0] * N
dist = [0.0] * N


def drive(k):
    x, last = G[k], bondp(G[k], k)
    rnd = random.Random(k)
    while not stop.is_set() and k in alive:
        try:
            b = bondpos(x, k)
            l = [(d, p) for d, p in living(x, b, 1400) if abs(guard(x, p)['pos'][1] - b[1]) < 250] if b else []
            if l and rnd.random() < 0.75:
                p = l[0][1]
                aim_guard(x, k, p); time.sleep(0.08); aim_guard(x, k, p); x.send('FIRE=1'); fired[k] += 1
                t0 = time.time()
                while time.time() - t0 < 0.5:
                    aim_guard(x, k, p); time.sleep(0.03)
            else:
                look(x, k, yaw(x, k) + rnd.choice([-90, -45, 0, 0, 45, 90]), 0); x.send('L=0,32767,40'); time.sleep(0.9)
            n = bondp(x, k)
            if n and last: dist[k] += min(400, math.dist(n, last))
            last = n
        except Exception as e:
            print('driver', k, 'stopped:', repr(e)[:120], flush=True); return


for k, x in enumerate(G):
    cv(x, 'ge_coop_test_god', 'true')
time.sleep(1)
for k, x in enumerate(G):
    ammo(x, k); give(x, k, [8, 13, 9, 15][k])
print('stage', [x.stage() for x in G], 'weapons in hand', [cur(x, k) for k, x in enumerate(G)])
for r in range(N):
    print('  PC%d sees weapons %s' % (r, [cur(G[r], j) for j in range(N)]))
alive = set(range(N))
dead0 = [sum(1 for *_, a in chrs(x) if a in (4, 5)) for x in G]
print('\n'.join(compare(range(N)))); shot('start', range(N))
cv(h, 'ge_coop_test_spawn_at_bond', 'true')
T = [threading.Thread(target=drive, args=(k,), daemon=True) for k in range(N)]
for t in T: t.start()
t0 = time.time(); step = 0
while time.time() - t0 < mins * 60:
    time.sleep(20); step += 1
    if step % 2 == 1 and len(living(h, bondpos(h, 0), 1400)) < 5: cv(h, 'ge_coop_test_spawn', 3)
    if step % 3 == 0:
        print('%3d s' % (time.time() - t0), ' | '.join(compare(sorted(alive))), '| private MB, working MB, handles:', [mem(pids[k]) for k in sorted(alive)], flush=True)
shot('mid', range(N))
if quit_:
    k = N - 1
    print('stopping player %d (pid %d, %s)' % (k, pids[k], names[k]))
    alive.discard(k); time.sleep(1.2)
    subprocess.run(['taskkill', '/PID', str(pids[k]), '/F'], capture_output=True)
    for s in (3, 10, 20, 30):
        time.sleep(s - (0 if s == 3 else {10: 3, 20: 10, 30: 20}[s]))
        print('+%2d s: %s' % (s, ' | '.join(compare(sorted(alive)))), 'menus', [G[q].menu() for q in sorted(alive)], 'stages', [G[q].stage() for q in sorted(alive)],
              'player slots', [[bool(G[q].u32(0x82F1FA98 + 4 * j)) for j in range(N)] for q in sorted(alive)], flush=True)
    shot('quit', sorted(alive))
    time.sleep(20); print('+50 s:', ' | '.join(compare(sorted(alive))), flush=True)
stop.set(); time.sleep(1.5)
print('walked', [round(v) for v in dist], 'trigger pulls', fired)
print('host statistics rows [shots, 6 hit places, kills]:', [kills(h, k) for k in range(N)])
print('real kills on the host (player+8312):', [h.u32(player(h, k) + 8312) for k in range(N)])
print('own statistics rows:', [kills(G[k], k) for k in sorted(alive)])
if end_:
    cv(h, 'ge_coop_test_end_complete', 'true'); time.sleep(0.3); cv(h, 'ge_coop_test_end_level', 'true')
    t0 = time.time()
    while time.time() - t0 < 40 and not all(G[k].menu() in (13, 14) for k in alive): time.sleep(0.3)
    time.sleep(1.5); shot('end', sorted(alive))
    print('end: menus', [G[k].menu() for k in sorted(alive)], 'after %.1f s' % (time.time() - t0))
    for k in sorted(alive): G[k].send('A')
    time.sleep(2.5); shot('stats', sorted(alive)); print('  then', [G[k].menu() for k in sorted(alive)])
for k in range(N):
    print(names[k], 'crash lines', len(lines(k, 'Game crashed')), 'errors', len(lines(k, '[error]')), 'last ge minute:', (lines(k, 'ge minute') or ['-'])[-1][-110:])
