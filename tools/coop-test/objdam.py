# Dam on 00 Agent, end to end, every objective done by the guest (COOPB) while the host (COOPA) stands
# at the start: the four alarms shot, the covert modem thrown onto its monitor, the data backup started
# at a mainframe, the bungee jump, then the exit press. After each step: the objective statuses on the
# host (it works them out) and on the guest (sent by the host), and the level script's flags.
# Start the copies with: NET_STAGE=33 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2
# Usage: objdam.py <mp-test dir> [shots dir with winshot.py] [steps...]
#   steps: alarms modem backup bungee (default all)
import os, sys, time, math
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *

SHOTS = sys.argv[2] if len(sys.argv) > 2 and os.path.isdir(sys.argv[2]) else None
steps = [a for a in sys.argv[2:] if a in ('alarms', 'modem', 'backup', 'bungee')] or ['alarms', 'modem', 'backup', 'bungee']
P = Pair(sys.argv[1], SHOTS, 'dam')
h, g = P.h, P.g
shot, log_lines, report, tag_obj = P.shot, P.log_lines, P.report, P.tag_obj
GUEST = 1

ALARMS = [  # tag, position, pads to shoot from
    (0, (5462, 83, -3324), [180, 404, 369]),
    (1, (-338, 81, -4408), [245, 258, 26]),
    (2, (-5522, 92, -3479), [210, 191, 28]),
    (3, (15012, 66, 2376), [137, 109, 20]),
]
MONITOR = (14618, 58, 1751)      # tag 5: the modem goes on it
MAINFRAME7 = (14133, -548, 1438)  # tag 7 (tag 6 beside it)


g.send('CVAR=ge_coop_test_god=true')
h.send('CVAR=ge_coop_test_god=true')
g.send('CVAR=ge_coop_test_list_tags=8')
time.sleep(1.5)
report('start')

if 'alarms' in steps:
    print('PP7 in hand:', hold(g, GUEST, 5, 'Y'))
    for tag, pos, pads in ALARMS:
        how = P.shoot(GUEST, tag, pos, pads)
        time.sleep(1)
        obj = tag_obj(tag)
        print('alarm %d: %s; destroyed on the guest %s, on the host %s' % (tag, how, destroyed(g, obj), destroyed(h, obj)))
    report('alarms')
    shot('alarms')

if 'modem' in steps:
    print('modem in hand (B):', hold(g, GUEST, 47, 'B'))
    # In front of the monitor, on the floor below. A guard's hit pushes a Bond up to 2 m (the game's own push), and the
    # modem only lands from the pad: put him back until he still stands there once he has aimed.
    for attempt in range(8):
        warp(g, 60, face=(MONITOR[0], MONITOR[2]), turn=-7)
        aim_up(g, GUEST, MONITOR, up=7)
        px, _, pz = pad_pos(g, 60)
        x, _, z = bondpos(g, GUEST)
        if math.hypot(x - px, z - pz) < 12:
            break
    print('throw from (%.0f %.0f %.0f)' % bondpos(g, GUEST), 'yaw %.2f pitch %.2f' % (yaw(g, GUEST), pitch(g, GUEST)))
    g.send('FIRE=1')
    t0, path = time.time(), []
    while time.time() - t0 < 3:  # the modem's way through the air
        q, n = g.u32(0x82F3038C), 0
        while q and n < 3000:
            if g.u8(q) == 4 and g.u32(q + 8) and g.u8(g.u32(q + 8) + 128) == 47:
                at = tuple(round(g.f32(q + 12 + 4 * k)) for k in range(3))
                if not path or path[-1][1] != at: path.append((round(time.time() - t0, 2), at))
            q, n = g.u32(q + 40), n + 1
        time.sleep(.01)
    print('flight', path[:3], '...', path[-3:], 'aim after yaw %.2f pitch %.2f' % (yaw(g, GUEST), pitch(g, GUEST)))
    print('on the monitor here:', children(g, g.u32(tag_obj(5) + 16)))
    report('modem')
    shot('modem')

if 'backup' in steps:
    print('PP7 in hand:', hold(g, GUEST, 5, 'Y'))
    # Pad 17 is in front of the mainframe tag 7; A there uses it (tested 2026-12-20).
    used = False
    for attempt in range(3):
        warp(g, 17, face=(MAINFRAME7[0], MAINFRAME7[2]))
        aim_up(g, GUEST, (MAINFRAME7[0], MAINFRAME7[1] + 30, MAINFRAME7[2]))
        before = log_lines('COOPB', 'GECOOP switch', 1)
        g.send('A')
        time.sleep(1.2)
        after = log_lines('COOPB', 'GECOOP switch', 1)
        if after != before and after and 'type 3)' in after[0]:
            used = True
            print('used with A from pad 17: %s' % after[0])
            break
    if not used:
        g.send('CVAR=ge_coop_test_activate_type=3')
        print("no mainframe in reach of A; used by the test command (the game's use function)")
    time.sleep(2)
    shot('backup_countdown')
    time.sleep(10)
    report('data backup')

if 'bungee' in steps:
    warp(g, 330)
    for t in range(15):
        time.sleep(1)
        if h.u32(0x82F1F920) == 7 and g.u32(0x82F1F920) == 7:
            break
    report('bungee')
    print('camera modes host %d guest %d (7 = the exit)' % (h.u32(0x82F1F920), g.u32(0x82F1F920)))
    time.sleep(4)
    shot('bungee_black')
    g.send('A')  # the guest's press after the end fade
    for t in range(15):
        time.sleep(1)
        if h.u32(0x830878DC) == 8 and g.u32(0x830878DC) == 8:
            break
    time.sleep(2)
    print('match state host %d guest %d (8 = over)' % (h.u32(0x830878DC), g.u32(0x830878DC)))
    print('host :', log_lines('COOPA', 'mission over', 1), log_lines('COOPA', 'ended the level', 1))
    print('guest:', log_lines('COOPB', "level's end asked", 1))
    shot('end')
