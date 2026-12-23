# Guards' stray shots at objects, on Dam: a Bond (the guest's or the host's) stands in front of the two mainframes (pad 17), where a guard
# shoots at him, and the mainframes' damage is followed on both PCs. The same steps for host and guest = no shot counts twice.
# Start with: NET_STAGE=33 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
# Usage: strayshots.py <mp-test dir> host|guest [seconds, default 40] [blow]
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *

who = sys.argv[2]
secs = float(sys.argv[3]) if len(sys.argv) > 3 else 40
P = Pair(sys.argv[1])
h, g = P.h, P.g
me, i = (h, 0) if who == 'host' else (g, 1)
for x in (h, g):
    x.send('CVAR=ge_coop_test_god=true')
g.send('CVAR=ge_coop_test_list_tags=8')
time.sleep(1.5)
hold(me, i, 5, 'Y')
warp(me, 137); me.send('FIRE=2'); time.sleep(2)   # a loud shot, as at the alarm there
objs = [P.tag_obj(6), P.tag_obj(7)]


def fields(x, o):
    return struct.unpack('>32f', x.read(o + 0x40, 128)), x.u32(o)


first = {(n, k): fields(x, o) for n, x in (('host', h), ('guest', g)) for k, o in enumerate(objs)}
warp(me, 17, face=(14133, 1438))
if 'blow' in sys.argv:   # he shoots mainframe 7 to pieces himself: what its blast does to 6
    aim_up(me, i, (14133, -518, 1438))
    for _ in range(8):
        if destroyed(me, objs[1]):
            break
        me.send('FIRE=2'); time.sleep(.5)
t0 = time.time(); last = dict(first); shots0 = None; n = 0
while time.time() - t0 < secs:
    for (w, k), old in list(last.items()):
        x = h if w == 'host' else g
        new = fields(x, objs[k])
        d = [(round(old[0][12]), round(new[0][12]))]   # +0x70: damage taken, broken at more than 1000
        if d[0][0] != d[0][1] or (new[1] ^ old[1]) & 0x8000:
            n += w == 'host'
            print('%6.2f %-5s mainframe %d %s state %08X' % (time.time() - t0, w, 6 + k, d[:4], new[1]), flush=True)
        last[w, k] = new
    time.sleep(.02)
print('END %s stood there %.0f s: destroyed host %s guest %s, %d changes on the host' %
      (who, secs, [destroyed(h, o) for o in objs], [destroyed(g, o) for o in objs], n))
print(P.log_lines('COOPA', ' sent, ', 1))
