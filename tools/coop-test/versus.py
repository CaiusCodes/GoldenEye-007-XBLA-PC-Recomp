# versus.py <lane folder> [secs]: a normal System Link match (co-op off) between COOPA and COOPB, started with
#   NET_STAGE=0 bash coopn.sh 2 <tag>
# Both walk and each PC must see the other where it is; then the guest is stood in front of the host and shoots
# it: health, death and respawn must be the same on both PCs. No co-op code may run (only the lobby's own line).
import sys, os, time, glob, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rig import *
from objlib import *
M = sys.argv[1].rstrip('/') + '/'
h, g = [attach(M + f, find_pid(M + f)) for f in ('COOPA', 'COOPB')]
X = (h, g)
pos = lambda x, i: [round(v) for v in bondpos(x, i)]
print('stage', h.u32(0x82423E00), g.u32(0x82423E00), 'level frame', h.u32(0x82F1E71C), g.u32(0x82F1E71C))
start = [pos(h, 0), pos(g, 1)]
for k in range(3):
    for x in X: x.send('L=0,32767,40')
    time.sleep(1.5)
print('host  own PC', pos(h, 0), 'on the guest', pos(g, 0), 'walked', round(math.dist(start[0], pos(h, 0))))
print('guest own PC', pos(g, 1), 'on the host ', pos(h, 1), 'walked', round(math.dist(start[1], pos(g, 1))))
state = lambda: [(round(x.f32(player(x, 0) + 484), 2), x.u32(player(x, 0) + 480)) for x in X]
print('host health, dead on host / guest:', state())
for x in (h,):
    x.send('HARM=2')
last = None
t = time.time()
while time.time() - t < 25:
    s = state()
    if s != last: print('  %.1f s' % (time.time() - t), s)
    last = s
    if s[0][1] and s[1][1]: h.send('START')
    elif not s[0][1]: h.send('HARM=2')
    time.sleep(.7)
for f in ('COOPA', 'COOPB'):
    log = max(glob.glob(M + f + '/logs/*.log'), key=os.path.getmtime)
    text = open(log, errors='replace').read()
    lines = [l[60:200] for l in text.splitlines() if 'GECOOP' in l]
    print(f, 'co-op lines', len(lines), lines[:3], 'crash', 'Unhandled' in text or 'Game crashed' in text)
