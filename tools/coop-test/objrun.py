# Runway on 00 Agent, end to end, every objective done by the guest (COOPB) while the host (COOPA)
# stays at the start: the plane key from the hut's desk, the three heavy guns and the tagged target,
# then into the plane. The heavy guns stand up to the PP7, so those fall back on the test command.
# Start the copies with: NET_STAGE=35 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2
# Usage: objrun.py <mp-test dir> [shots dir with winshot.py]
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *

SHOTS = sys.argv[2] if len(sys.argv) > 2 and os.path.isdir(sys.argv[2]) else None
P = Pair(sys.argv[1], SHOTS, 'run')
h, g = P.h, P.g
GUEST = 1
KEY = (5917, -551, -7525)  # tag 2, on the hut's desk
PLANE = (10414, -567, -21010)  # tag 3
TARGETS = [(0, (7179, -458, -16635), [29]), (4, (7715, 268, -24796), [157, 166]),
           (5, (10640, 56, -25287), [164, 166]), (1, (11287, -106, -19884), [174, 173, 162])]

g.send('CVAR=ge_coop_test_god=true')
h.send('CVAR=ge_coop_test_god=true')
g.send('CVAR=ge_coop_test_list_tags=8')
time.sleep(1.5)
P.report('start')

# The key: into the hut from its far end (pad 82; pads 20 and 21 are the guards' spots), up to the desk.
before = len(P.log_lines('COOPB', 'pickup: player 1 took', 50))
for pad in (82, 79, 77):
    warp(g, pad, face=(KEY[0], KEY[2]))
    walk_to(g, GUEST, KEY[0], KEY[2], near=30, steps=40,
            done=lambda: len(P.log_lines('COOPB', 'pickup: player 1 took', 50)) > before)
    b = bondpos(g, GUEST)
    print('from pad %d: guest %.0f from the key' % (pad, math.hypot(b[0] - KEY[0], b[2] - KEY[2])))
    if len(P.log_lines('COOPB', 'pickup: player 1 took', 50)) > before:
        break
time.sleep(1.5)
print('guest:', P.log_lines('COOPB', 'pickup: player 1 took', 1))
print('host :', P.log_lines('COOPA', 'pickup: player 1 took', 1))
P.report('key')

print('PP7 in hand:', hold(g, GUEST, 5, 'Y'))
for tag, pos, pads in TARGETS:
    how = P.shoot(GUEST, tag, pos, pads, tries=5)
    time.sleep(1)
    obj = P.tag_obj(tag)
    print('tag %d: %s; destroyed on the guest %s, on the host %s' % (tag, how, destroyed(g, obj), destroyed(h, obj)))
P.report('guns')

# The plane: up to it and use it.
warp(g, 162, face=(PLANE[0], PLANE[2]))
walk_to(g, GUEST, PLANE[0], PLANE[2], near=150, steps=40)
g.send('A')
for t in range(20):
    time.sleep(1)
    if h.u32(0x830878DC) >= 8 and g.u32(0x830878DC) >= 8:
        break
P.report('plane')
print('match state host %d guest %d (8 or more = over)' % (h.u32(0x830878DC), g.u32(0x830878DC)))
print('host :', P.log_lines('COOPA', 'mission over', 1), P.log_lines('COOPA', 'ended the level', 1))
print('guest:', P.log_lines('COOPB', "level's end asked", 1))
time.sleep(2)
P.shot('end')
