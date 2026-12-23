# no respawns left: the guest falls (the mission goes on), then the host falls too: the mission fails
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play()
def st(): return [(x.u32(0x82F1F920), x.u32(0x830878DC), x.u32(0x8272B35C)) for x in T.x], [x.u32(player(x, i) + 480) if player(x, i) else None for i, x in enumerate(T.x)]
for w in (1, 0):
    T.god(w, False); time.sleep(.4); print('Bond', w, 'dropped', st()); warp(T.x[w], 147); t = time.time(); last = None
    while time.time() - t < 20:
        if T.x[w].u32(0x8272B35C) == 12: T.x[w].send('START')
        s = st()
        if s != last: print('  %5.1f (camera, match, menu) %s down %s' % (time.time() - t, s[0], s[1]), flush=True); last = s
        if h.u32(0x8272B35C) == 13: break
        time.sleep(.5)
print('alive', h.alive(), g.alive())
