# Dam (stage 33): the covert modem thrown at its monitor again and again, by the host and by the guest from the same
# place with the same aim. Does a guest's throw land as a host's does? modemloop.py <mp-test dir> [rounds] [1 = guest first]
# Only a match's FIRST throw meets an empty monitor; the later ones can bounce off the modems already on it.
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *
P = Pair(sys.argv[1], None, 'modem'); X = (P.h, P.g); N = ('host', 'guest'); rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 8
MONITOR = (14618, 58, 1751)
for x in X: x.send('CVAR=ge_coop_test_god=true')
time.sleep(1); hits = [0, 0]; n = [0, 0]
def cv(x, name, v): x.send('CVAR=%s=%s' % (name, v))
from poke import Poker
def ammo(x, i):
    p = Poker(x)
    for t in range(1, 30): p.w32(player(x, i) + 4580 + 4 * t, 50)
FIRST = int(sys.argv[3]) if len(sys.argv) > 3 else 0  # 1: the guest throws first
for r in range(rounds):
    for i, x in (((0, P.h), (1, P.g)), ((1, P.g), (0, P.h)))[FIRST]:
        cv(x, 'ge_coop_test_give_item', 47); time.sleep(.6); ammo(x, i); time.sleep(.3)
        ok = hold(x, i, 47, 'B')
        warp(x, 60, face=(MONITOR[0], MONITOR[2]), turn=-7); time.sleep(.5)
        aim_up(x, i, MONITOR, up=7)
        at, py, pp = bondpos(x, i), yaw(x, i), pitch(x, i); hp = x.f32(player(x, i) + 216)
        folder = 'COOP' + 'AB'[i]; before = P.log_lines(folder, 'item 47 (id', 1); x.send('FIRE=1')
        t0 = time.time(); line = None
        while time.time() - t0 < 5 and not line:
            time.sleep(.2); now = P.log_lines(folder, 'item 47 (id', 1)
            if now != before and now: line = now[0]
        after = (yaw(x, i), pitch(x, i)); hit = bool(line) and ' on 00000000' not in line
        n[i] += 1; hits[i] += hit
        print(r, N[i], 'in hand', ok, 'from (%.0f %.0f %.0f)' % at, 'yaw %.1f pitch %.1f' % (py, pp), 'after %.1f %.1f' % after, 'HIT ' if hit else 'miss', (line or 'nothing thrown')[:60], flush=True)
        warp(x, 109); time.sleep(.5)
print('END hits host %d of %d, guest %d of %d' % (hits[0], n[0], hits[1], n[1]))
