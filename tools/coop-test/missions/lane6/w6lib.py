# Lane 6 helpers: weapons, guards and objects compared on both PCs.
import sys, time, math, struct
from objlib import *
from natlib import *
from poke import Poker

WEAPONS = {1: 'fists', 2: 'hunting knife', 3: 'throwing knife', 4: 'PP7', 5: 'PP7 silenced', 6: 'DD44', 7: 'Klobb', 8: 'KF7',
           9: 'ZMG', 10: 'D5K', 11: 'D5K silenced', 12: 'Phantom', 13: 'AR33', 14: 'RC-P90', 15: 'shotgun', 16: 'auto shotgun',
           17: 'sniper', 18: 'Cougar', 19: 'golden gun', 20: 'silver PP7', 21: 'gold PP7', 22: 'Moonraker laser', 23: 'watch laser',
           24: 'grenade launcher', 25: 'rocket launcher', 26: 'grenade', 27: 'timed mine', 28: 'proximity mine', 29: 'remote mine',
           30: 'detonator', 31: 'taser', 32: 'tank shells'}


def cur(x, i):
    return x.u32(player(x, i) + 2344)


def cv(x, name, val):
    x.send('CVAR=%s=%s' % (name, val))


def ammo(x, i, n=50):
    p = Poker(x)
    b = player(x, i) + 4580
    for t in range(1, 30):
        p.w32(b + 4 * t, n)


def give(x, i, item, tries=45):
    """Give an item with ammo and cycle the guns until it is in hand."""
    ammo(x, i)
    cv(x, 'ge_coop_test_give_item', item)
    time.sleep(0.6)
    ammo(x, i)
    t0 = time.time()
    for _ in range(tries):
        if cur(x, i) == item:
            time.sleep(0.8)
            return True
        was = cur(x, i)
        x.send('Y')
        t0 = time.time()
        while time.time() - t0 < 1.5 and cur(x, i) == was:
            time.sleep(0.03)
        time.sleep(0.25)
    return cur(x, i) == item


def guard(x, prop):
    """(chr, action, damage, max damage, right gun, left gun, position) of a guard prop, None when it is gone."""
    if x.u8(prop) != 3:
        return None
    c = x.u32(prop + 8)
    if not c or not x.u32(c + 28):
        return None
    return dict(chr=c, act=x.u8(c + 7), dmg=x.f32(c + 0xFC), mx=x.f32(c + 0x100), gunr=x.u32(c + 352), gunl=x.u32(c + 356),
                pos=(x.f32(prop + 12), x.f32(prop + 16), x.f32(prop + 20)), num=x.u8(c + 1))


def gs(d):
    return 'gone' if d is None else 'act %d dmg %.2f/%.2f guns %d%d' % (d['act'], d['dmg'], d['mx'], d['gunr'] != 0, d['gunl'] != 0)


def props(x, types=(1, 4), objtypes=None):
    """[(prop, prop type, obj, obj type, position)] on the active list."""
    out, p, n = [], x.u32(PROPS), 0
    while p and n < 5000:
        t = x.u8(p)
        if t in types:
            o = x.u32(p + 8)
            ot = x.u8(o + 3) if o else None
            if objtypes is None or ot in objtypes:
                out.append((p, t, o, ot, (x.f32(p + 12), x.f32(p + 16), x.f32(p + 20))))
        p = x.u32(p + 40)
        n += 1
    return out


def weapons_on_floor(x):
    """Weapon props lying in the level: [(prop, weapon number, position)]."""
    return [(p, x.u8(o + 128), pos) for p, t, o, ot, pos in props(x, (4,)) if o]


def living(x, near=None, rmax=1e9):
    """Living guards sorted by distance from a point: [(d, prop)]."""
    out = []
    for prop, c, pos, act in chrs(x):
        if act in (4, 5) or not x.u32(c + 28):
            continue
        d = math.hypot(pos[0] - near[0], pos[2] - near[2]) if near else 0
        if d <= rmax:
            out.append((d, prop))
    return sorted(out)


_pk = {}


def look(x, i, yaw_deg, pitch_deg):
    """Set this copy's Bond's heading and tilt directly (rig only: the look stick is too slow to follow a guard)."""
    pk = _pk.setdefault(x.pid, Poker(x))
    b = player(x, i)
    pk.wf(b + 596, yaw_deg % 360)
    pk.wf(b + 612, max(-85.0, min(85.0, pitch_deg)))


def aim_point(x, i, t):
    ex, ey, ez = eye(x, i)
    look(x, i, math.degrees(math.atan2(-(t[0] - ex), t[2] - ez)), math.degrees(math.atan2(t[1] - ey, math.hypot(t[0] - ex, t[2] - ez))))


def aim_guard(x, i, prop, dy=0.0):
    d = guard(x, prop)
    if d is None:
        return False
    aim_point(x, i, (d['pos'][0], d['pos'][1] + dy, d['pos'][2]))
    return True


def fire_at(x, i, prop, pulls=1, secs=0.6, dy=0.0):
    """Pull the trigger while keeping the aim on a guard."""
    aim_guard(x, i, prop, dy)
    time.sleep(0.15)
    aim_guard(x, i, prop, dy)
    x.send('FIRE=%d' % pulls)
    t0 = time.time()
    while time.time() - t0 < secs:
        aim_guard(x, i, prop, dy)
        time.sleep(0.02)


def hp(x, i):
    p = player(x, i)
    return x.f32(p + 484), x.s32(p + 480)


def kills(x, i):
    """The player's statistics row (shots, 6 hit places, kills) on this PC."""
    b = 0x82F1FAB0 + 112 * i
    return [x.u32(b + 4 * k) for k in range(8)]


def destroyed_set(x):
    return {p for p, t, o, ot, pos in props(x, (1,)) if o and x.u8(o + 2) & 0x80}


def newest(P, folder, pat, n=5):
    return P.log_lines(folder, pat, n)


def gprop(P, prop):
    """The guest's own prop for a guard of the host's (guards made during play have another prop there)."""
    import re
    for l in reversed(P.log_lines('COOPB', 'shown here as', 100000)):
        m = re.match(r'net: host guard ([0-9A-F]{8}) .*shown here as ([0-9A-F]{8})', l)
        if m and int(m.group(1), 16) == prop:
            return int(m.group(2), 16)
    return prop
