# l2.py: lane 2 helpers on top of objlib/natlib (either PC can act; objective statuses compared; debrief wait)
import sys, os, time, math, re
from objlib import *
from natlib import *

CAM, MATCH, MENU = 0x82F1F920, 0x830878DC, 0x8272B35C
MENU_LEVEL_ON = 0x83063790
OBJ_STATUS = 0x82F1FC94


def ready(P, secs=150):
    h, g = P.h, P.g
    t0 = time.time()
    while time.time() - t0 < secs and not (h.u32(CAM) == 4 and g.u32(CAM) == 4):
        time.sleep(0.3)
    ok = h.u32(CAM) == 4 and g.u32(CAM) == 4
    print('first person on both:', ok, flush=True)
    return ok


def god(P, on=True):
    for x in (P.h, P.g):
        x.send('CVAR=ge_coop_test_god=' + ('true' if on else 'false'))
    time.sleep(0.3)


def tags(P, n):
    P.g.send('CVAR=ge_coop_test_list_tags=%d' % n)
    P.h.send('CVAR=ge_coop_test_list_tags=%d' % n)
    time.sleep(1.5)
    out = {}
    for l in P.log_lines('COOPB', 'test: tag', 400):
        m = re.search(r'tag (\d+) object ([0-9A-F]+) type (\d+) model (-?\d+) pad (-?\d+) prop ([0-9A-F]+) at \(([-\d]+), ([-\d]+), ([-\d]+)\)', l)
        if m:
            out[int(m[1])] = dict(obj=int(m[2], 16), type=int(m[3]), model=int(m[4]), pad=int(m[5]), prop=int(m[6], 16),
                                  pos=(int(m[7]), int(m[8]), int(m[9])))
    return out


def status(P):
    """(host statuses, guest statuses) of the last objective lines in the logs, as lists of strings."""
    hl = (P.log_lines('COOPA', 'GECOOP objectives: status', 1) or ['-'])[0]
    gl = (P.log_lines('COOPB', 'objectives from the host', 1) or ['-'])[0]
    f = lambda s: list((re.search(r'status (\d+)', s) or [0, ''])[1])
    return f(hl), f(gl)


def step(P, what, shot=True):
    time.sleep(1.5)
    a, b = status(P)
    fa, fb = P.h.u32(STAGE_FLAGS), P.g.u32(STAGE_FLAGS)
    print('== %-26s status host %s guest %s %s | flags %08X %08X %s | cam %s/%s match %s/%s' % (
        what, ''.join(a), ''.join(b), 'same' if a[:len(b)] == b[:len(a)] else 'DIFFERENT', fa, fb,
        'same' if fa == fb else 'differ', P.h.u32(CAM), P.g.u32(CAM), P.h.u32(MATCH), P.g.u32(MATCH)), flush=True)
    if shot:
        P.shot(what.replace(' ', '_'))
    return a, b


def wait_flag(P, flag, secs, who=None):
    x = who or P.h
    t0 = time.time()
    while time.time() - t0 < secs:
        if x.u32(STAGE_FLAGS) & flag:
            return round(time.time() - t0, 1)
        time.sleep(0.25)
    return None


def weapon(x, i):
    return x.u32(player(x, i) + 2344)


def inv(P):
    P.h.send('CVAR=ge_coop_test_inventory=true')
    P.g.send('CVAR=ge_coop_test_inventory=true')
    time.sleep(0.8)
    f = lambda c: {int(m[0]): (m[1], m[2].strip()) for m in
                   (re.search(r'test: player (\d) \((\w+, \w+)\) carries(.*)', l).groups()
                    for l in P.log_lines(c, 'test: player', 40) if ') carries' in l)}
    return f('COOPA'), f('COOPB')


def shoot(P, x, i, obj, pos, pads, tries=3, up=12, fire='FIRE=2'):
    """This copy's Bond shoots an object from these pads until it is destroyed."""
    for pad in pads:
        if destroyed(x, obj):
            break
        warp(x, pad, face=(pos[0], pos[2]))
        aim_up(x, i, (pos[0], pos[1] + up, pos[2]))
        for _ in range(tries):
            x.send(fire)
            time.sleep(1.6)
            if destroyed(x, obj):
                return 'shot from pad %d' % pad
    return 'already destroyed' if destroyed(x, obj) else 'NOT destroyed'


def both_destroyed(P, obj):
    return destroyed(P.h, obj), destroyed(P.g, obj)


def props(x, types=None):
    out = []
    p, n = x.u32(PROPS), 0
    while p and n < 4000:
        t = x.u8(p)
        if t in (1, 2, 4):
            o = x.u32(p + 8)
            if o and (types is None or x.u8(o + 3) in types):
                out.append((p, t, o, x.u8(o + 3), (x.f32(p + 12), x.f32(p + 16), x.f32(p + 20))))
        p = x.u32(p + 40)
        n += 1
    return out


def doors(x):
    """Every door: (prop, obj, pos, open amount as the door's +0xB4..?)"""
    return props(x, (1, 2))


def alive_chrs(x, body=None):
    return [c for c in chrs(x, body) if c[3] not in (4, 5)]


def debrief(P, secs=60, press=None):
    """Wait for the report menu on both PCs (press: (copy, word, every s) pressed meanwhile)."""
    h, g = P.h, P.g
    t0 = time.time(); k = 0; first = {}
    while time.time() - t0 < secs:
        mh, mg = h.u32(MENU), g.u32(MENU)
        sh, sg = h.stage(), g.stage()
        if sh == 90 and mh in (13, 14): first.setdefault('host', round(time.time() - t0, 1))
        if sg == 90 and mg in (13, 14): first.setdefault('guest', round(time.time() - t0, 1))
        if len(first) == 2: break
        if press and k % int(press[2] / 0.5) == 0:
            press[0].send(press[1])
        k += 1
        time.sleep(0.5)
    print('debrief: menu host %s guest %s, stage %s/%s, seen after %s' % (h.u32(MENU), g.u32(MENU), h.stage(), g.stage(), first), flush=True)
    print('   host :', P.log_lines('COOPA', 'mission over', 1), P.log_lines('COOPA', 'ended the level', 1), P.log_lines('COOPA', 'debrief', 2))
    print('   guest:', P.log_lines('COOPB', 'mission over', 1), P.log_lines('COOPB', "level's end", 1), P.log_lines('COOPB', 'debrief', 2))
    time.sleep(2)
    P.shot('debrief')
    return len(first) == 2


def crashes(P):
    a = P.log_lines('COOPA', 'Game crashed', 3); b = P.log_lines('COOPB', 'Game crashed', 3)
    print('crashes: host %s guest %s; alive %s %s' % (a, b, P.h.alive(), P.g.alive()))


def look_at(x, i, pos, up=0.0):
    """Turn and tilt this copy's Bond to face pos from where it stands."""
    bx, _, bz = bondpos(x, i)
    turn_to(x, i, yaw_to(bx, bz, pos[0], pos[2]), tol=2.0)
    return aim_up(x, i, pos, up)


def die_and_respawn(P, x, i, secs=40):
    """god off, HARM=2 on this copy's Bond, wait for the respawn, god on. Returns the seconds it took."""
    both_up(P)
    x.send('CVAR=ge_coop_test_god=false')
    time.sleep(0.5)
    x.send('HARM=2')
    dead = None
    t0 = time.time()
    while time.time() - t0 < secs:
        if x.u32(player(x, i) + 216) or False:
            pass
        d = P.log_lines('COOP' + 'AB'[i], 'respawn player %d (here)' % i, 1)
        if d and d != dead_before.get(i):
            dead = round(time.time() - t0, 1)
            break
        if int((time.time() - t0) * 2) % 4 == 0:
            x.send('START')
        time.sleep(0.5)
    god(P, True)
    return dead


dead_before = {}


def mark_respawns(P):
    for i in (0, 1):
        dead_before[i] = P.log_lines('COOP' + 'AB'[i], 'respawn player %d (here)' % i, 1)


def both_up(P, secs=30):
    """Get every downed Bond back up (START on its own PC), so that a test never ends the mission by accident."""
    t0 = time.time(); said = False
    while time.time() - t0 < secs:
        a, b = inv(P)
        down = [i for i, c in ((0, a), (1, b)) if 'down' in c.get(i, ('', ''))[0]]
        if not down:
            return True
        if not said:
            print('down (explosion?):', down, 'pressing START'); said = True
        for i in down:
            (P.h, P.g)[i].send('START')
        time.sleep(1.0)
    print('STILL DOWN', down)
    return False
