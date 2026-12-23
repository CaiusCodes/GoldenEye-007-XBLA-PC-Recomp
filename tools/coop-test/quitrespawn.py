# A player who has quit doesn't keep a lost mission open (2 copies, god mode off, coopn.sh ... --ge_coop_respawns=1).
# The guest dies and stays down with a respawn left, its program is stopped; the host uses its respawn and dies again:
# the mission must fail once the guest counts as gone (30 s without a packet). quitrespawn.py T M R tag
import os, subprocess, sys, time
sys.path.insert(0, sys.argv[1])
from objlib import *
from rig import find_pid
M = sys.argv[2].rstrip('/') + '/'
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
dead = lambda i: h.u32(player(h, i) + 480) != 0 if player(h, i) else None
t0 = time.time()
say = lambda what: print('%6.1f %s: dead on the host %s %s, match state %d' % (time.time() - t0, what, dead(0), dead(1), h.u32(0x830878DC)), flush=True)


def kill(x, i):
    for k in range(6):
        x.send('HARM=2'); time.sleep(1)
        if x.u32(player(x, i) + 480): return True
    return False


kill(g, 1); say('guest down, one respawn left')
pid = find_pid(M + 'COOPB')
subprocess.run(['taskkill', '/F', '/PID', str(pid)], capture_output=True); tq = time.time(); say('guest program stopped')
kill(h, 0); say('host down'); time.sleep(5)
for k in range(15):
    h.send('START'); time.sleep(0.7)
    if not dead(0): break
say('host back'); time.sleep(3)
kill(h, 0); say('host down, none left')
while time.time() - tq < 90 and h.u32(0x830878DC) < 8: time.sleep(0.5)
say('%.0f s after the quit' % (time.time() - tq))
print('PASS' if h.u32(0x830878DC) >= 8 else 'FAIL: the mission is still open')
