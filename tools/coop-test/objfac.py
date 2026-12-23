# Facility on 00 Agent, end to end, every objective done by the guest (COOPB) while the host (COOPA)
# stays in the vent: Dr. Doak appears (a level script spawns him on the host when a Bond reaches the
# toilets), the laboratory area, Doak's decoder, 006 in the bottling room, the ten tanks, the exit.
# Start the copies with: NET_STAGE=34 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2
# Usage: objfac.py <mp-test dir> [shots dir with winshot.py]
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *

SHOTS = sys.argv[2] if len(sys.argv) > 2 and os.path.isdir(sys.argv[2]) else None
P = Pair(sys.argv[1], SHOTS, 'fac')
h, g = P.h, P.g
GUEST = 1
ALEC = (8698, -423, -3194)
TANKS = {t: (8936 if t % 2 else 9254, -478, -3150 - [0, 316, 689, 1005, 1381][(t - 1) // 2]) for t in range(1, 11)}
DOAK_LIST = 0x0425  # Dr. Doak's AI list


def doak(x):
    """Where Dr. Doak is on this copy (the chr whose AI runs list 0x425), or None."""
    ai = x.u32(0x82F303B4)
    start = end = 0
    starts = sorted(x.u32(ai + 8 * k) for k in range(400) if x.u32(ai + 8 * k))
    for k in range(400):
        if x.u32(ai + 8 * k) == 0:
            break
        if x.u32(ai + 8 * k + 4) == DOAK_LIST:
            start = x.u32(ai + 8 * k)
            end = min([s for s in starts if s > start] or [start + 200])
    prop, n = x.u32(PROPS), 0
    while prop and n < 3000:
        if x.u8(prop) == 3 and x.u32(prop + 8) and start <= x.u32(x.u32(prop + 8) + 260) < end:
            return x.f32(prop + 12), x.f32(prop + 16), x.f32(prop + 20)
        prop, n = x.u32(prop + 40), n + 1
    return None


def wait_flag(flag, secs):
    for t in range(secs):
        if h.u32(STAGE_FLAGS) & flag:
            return t
        time.sleep(1)
    return None


g.send('CVAR=ge_coop_test_god=true')
h.send('CVAR=ge_coop_test_god=true')
g.send('CVAR=ge_coop_test_list_tags=12')
time.sleep(1.5)
P.report('start')

# The toilets: the host's script spawns Doak when a Bond is in the room of pad 11.
warp(g, 11)
for w in ('L=0,32767,20', 'L=0,-32767,20'):
    g.send(w)
    time.sleep(0.6)
wait_flag(0x20000, 10)
d = doak(h)
print('Doak on the host:', [round(v) for v in d] if d else None, '; on the guest:', doak(g) is not None)

# The laboratory area: the room of pad 86 (objective "enter room"): onto a pad in that room, a step.
warp(g, 84)
for w in ('L=0,32767,15', 'L=0,-32767,15'):
    g.send(w)
    time.sleep(0.5)
time.sleep(1.5)
P.report('laboratory')

# Doak: onto a pad in his room (his spawn pad is one of 238-244, taken by him), up to him, wait.
if d:
    base = g.u32(PADS)
    spawn = min(range(238, 245), key=lambda k: math.hypot(pad_pos(g, k)[0] - d[0], pad_pos(g, k)[2] - d[2]))
    room = g.u8(g.u32(base + 44 * spawn + 40) + 3)
    same = [(math.hypot(pad_pos(g, k)[0] - d[0], pad_pos(g, k)[2] - d[2]), k) for k in range(400)
            if g.u32(base + 44 * k + 36) and k != spawn and g.u32(base + 44 * k + 40)
            and g.u8(g.u32(base + 44 * k + 40) + 3) == room]
    same = sorted(x for x in same if x[0] > 80)
    print('Doak spawned at pad %d (room %d); going in from pad %d' % (spawn, room, same[0][1] if same else -1))
    if same:
        warp(g, same[0][1], face=(d[0], d[2]))
        walk_to(g, GUEST, d[0], d[2], near=120, steps=20)
    b = bondpos(g, GUEST)
    print('guest %.0f from Doak' % math.hypot(b[0] - d[0], b[2] - d[2]))
    print('Doak: flag 0x200 after', wait_flag(0x200, 40), 's')
P.report('doak')
P.shot('doak')

# 006 in the bottling room.
warp(g, 125, face=(ALEC[0], ALEC[2]))
print('006: flag 0x100 after', wait_flag(0x100, 40), 's')
P.report('006')

# The ten tanks.
print('PP7 in hand:', hold(g, GUEST, 5, 'Y'))
for tag, pos in TANKS.items():
    obj = P.tag_obj(tag)
    if destroyed(g, obj):
        how = 'blown up by a neighbour'
    else:
        pads = [k for _, k, _, _, _ in pads_near(g, pos[0], pos[2], 150, 600, pos[1], 150)[:3]]
        how = P.shoot(GUEST, tag, (pos[0], pos[1] + 40, pos[2]), pads)
    print('tank %d: %s' % (tag, how))
time.sleep(1)
print('tanks destroyed on the host:', sum(destroyed(h, P.tag_obj(t)) for t in TANKS), 'of 10')
P.report('tanks')
P.shot('tanks')

# The exit: the room of pad 309.
warp(g, 309)
for w in ('L=0,32767,15', 'L=0,-32767,15'):
    g.send(w)
    time.sleep(0.5)
for t in range(15):
    time.sleep(1)
    if h.u32(0x830878DC) >= 8 and g.u32(0x830878DC) >= 8:
        break
P.report('exit')
print('match state host %d guest %d (8 or more = over)' % (h.u32(0x830878DC), g.u32(0x830878DC)))
print('host :', P.log_lines('COOPA', 'mission over', 1), P.log_lines('COOPA', 'ended the level', 1))
print('guest:', P.log_lines('COOPB', "level's end asked", 1))
time.sleep(2)
P.shot('end')
