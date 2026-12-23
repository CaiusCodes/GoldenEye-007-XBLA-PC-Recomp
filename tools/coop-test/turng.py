import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players
f = sys.argv[1]; idx = int(sys.argv[2])
g = attach(f, find_pid(f)); p = players(g)[idx]
print('yaw before', round(g.f32(p + 0x254), 1))
for _ in range(5): g.send('R=26000,0,4'); time.sleep(0.15)
time.sleep(1)
print('yaw after', round(g.f32(p + 0x254), 1))
