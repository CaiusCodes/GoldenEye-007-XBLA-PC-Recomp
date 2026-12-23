import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players
f = sys.argv[1]; idx = int(sys.argv[2]); cmd = sys.argv[3]; n = int(sys.argv[4])
g = attach(f, find_pid(f))
def pos():
    p = players(g)[idx]; pr = g.u32(p + 428)
    return tuple(round(g.f32(pr + o)) for o in (12, 16, 20))
print('before', pos())
for _ in range(n): g.send(cmd); time.sleep(0.05)
time.sleep(1.5)
print('after', cmd, pos())
