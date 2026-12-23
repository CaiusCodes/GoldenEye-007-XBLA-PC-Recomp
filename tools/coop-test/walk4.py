# Can each copy's own Bond move? Forward, back, then turned 90 deg forward. walk4.py <folder>...
import sys, os, time, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players
def own(m):
    for i, p in enumerate(players(m)):
        if p and m.s32(p + 8528) >= 0: return i, p
    return -1, 0
def pos(m, p):
    pr = m.u32(p + 428); return (m.f32(pr + 12), m.f32(pr + 20))
res = []
for f in sys.argv[1:]:
    g = attach(f, find_pid(f)); i, p = own(g)
    moves = []
    for cmd in ('SUP', 'SDOWN', 'TURN', 'SUP'):
        a = pos(g, p)
        if cmd == 'TURN':
            for _ in range(5): g.send('R=26000,0,4'); time.sleep(0.15)
            time.sleep(0.5); continue
        for _ in range(8): g.send(cmd); time.sleep(0.03)
        time.sleep(2.0)
        b = pos(g, p); moves.append(round(math.hypot(b[0] - a[0], b[1] - a[1])))
    res.append((os.path.basename(f), i, moves))
print(res)
