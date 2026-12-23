# l4.py: lane 4's shared helpers on top of objlib/natlib (import after sys.path is set)
import math, os, re, struct, sys, time
from objlib import *
from natlib import *

CAM = 0x82F1F920
MATCH = 0x830878DC
MENU = 0x8272B35C
AITABLE = 0x82F303B4
W = {1: 'fist', 4: 'pp7', 5: 'pp7sil', 6: 'dd44', 7: 'klobb', 8: 'kf7', 9: 'zmg', 10: 'd5k', 11: 'd5ksil', 12: 'phantom',
     13: 'ar33', 14: 'rcp90', 15: 'shotgun', 16: 'autoshot', 17: 'sniper', 18: 'cougar', 19: 'goldengun', 20: 'silverpp7',
     21: 'goldpp7', 22: 'laser', 23: 'watchlaser', 24: 'gl', 25: 'rocket', 26: 'grenade', 27: 'timedmine', 28: 'proxmine',
     29: 'remotemine', 30: 'detonator', 31: 'taser', 32: 'tank'}
T0 = time.time()


def say(*a):
    print('%6.1f' % (time.time() - T0), *a, flush=True)


def wait_fp(P, secs=150):
    t0 = time.time()
    while time.time() - t0 < secs and not (P.h.u32(CAM) == 4 and P.g.u32(CAM) == 4):
        time.sleep(0.3)
    time.sleep(1.5)
    say('first person on both:', P.h.u32(CAM), P.g.u32(CAM), 'stage', P.h.stage(), P.g.stage())


def flags(P):
    return 'flags h %08X g %08X' % (P.h.u32(STAGE_FLAGS), P.g.u32(STAGE_FLAGS))


def wait_flag(P, bit, secs, who=None):
    x = who or P.h
    t0 = time.time()
    while time.time() - t0 < secs:
        if x.u32(STAGE_FLAGS) & bit:
            return time.time() - t0
        time.sleep(0.25)
    return None


def ailist_of(x, chr_):
    """(list id, offset, saved-as) of a chr's AI: the table entry holding its list pointer."""
    ai = x.u32(AITABLE)
    ptr, off = x.u32(chr_ + 0x104), x.u32(chr_ + 0x108) >> 16
    for k in range(400):
        p = x.u32(ai + 8 * k)
        if not p:
            break
        if p == ptr:
            return x.u32(ai + 8 * k + 4), off
    return ptr, off


NAME = ('host', 'guest', 'third', 'fourth')
FOLD = ('COOPA', 'COOPB', 'COOPC', 'COOPD')
HOST = [None]   # the host's copy (set by Pair below)


class Pair(Pair):
    def __init__(self, *a, **k):
        super().__init__(*a, **k)
        HOST[0] = self.h
        from rig import attach, find_pid
        self.pids, self.xs = [self.hp, self.gp], [self.h, self.g]
        for f in FOLD[2:]:   # a third copy that runs is part of the match (P.c, player 2)
            pid = find_pid(self.M + f) if os.path.isdir(self.M + f) else None
            if not pid: break
            self.pids.append(pid); self.xs.append(attach(self.M + f, pid))
        self.n = len(self.xs); self.c = self.xs[2] if self.n > 2 else None

    def xi(self):
        return [(x, i) for i, x in enumerate(self.xs)]

    def folders(self):
        return FOLD[:self.n]

    def shot(self, what):
        import subprocess
        ps = [subprocess.Popen([sys.executable, '-I', os.path.join(self.shots, 'winshot.py'), str(pid), os.path.join(self.shots, '%s_%s_%s.png' % (self.name, what, NAME[i]))],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for i, pid in enumerate(self.pids)]
        for q in ps: q.wait(20)

    def status(self):
        """Each PC's last status word in its log (the host works it out, the others hear it)."""
        out = []
        for i, f in enumerate(self.folders()):
            l = (self.log_lines(f, 'objectives: status' if i == 0 else 'objectives from the host', 1) or ['status -,'])[0]
            m = re.search(r'status (\S+?)[ ,]', l + ' '); out.append(m.group(1) if m else '-')
        return out

    def report(self, what):
        time.sleep(1.5); st = self.status(); fl = ['%X' % x.u32(STAGE_FLAGS) for x in self.xs]
        print('-- %s: status %s, script flags %s   %s' % (what, ' / '.join(st), ' / '.join(fl), 'SAME' if len(set(st)) == 1 and len(set(fl)) == 1 else 'DIFFERENT'), flush=True)


def chr_by_num(x, num):
    """The chr with this setup number. A guard spawned during play has the number a script gave it on the host only (the guest's
    copy is 5042 up): on the guest it is the unnumbered chr that stands where the host's stands."""
    for c in chrs(x):
        if struct.unpack('>h', x.read(c[1], 2))[0] == num:
            return c
    if HOST[0] is None or x is HOST[0]:
        return None
    for c in chrs(HOST[0]):
        if struct.unpack('>h', HOST[0].read(c[1], 2))[0] == num:
            near = [(d2(q[2], c[2]) + abs(q[2][1] - c[2][1]), q) for q in chrs(x) if struct.unpack('>h', x.read(q[1], 2))[0] >= 5042]
            near = [t for t in near if t[0] < 250]
            return min(near, key=lambda t: t[0])[1] if near else None
    return None


def chr_text(x, body=None, num=None):
    c = find_body(x, body) if body is not None else chr_by_num(x, num)
    if not c:
        return 'gone'
    lid, off = ailist_of(x, c[1])
    return 'act %d at (%.0f, %.0f, %.0f) list %X+%04X dmg %.1f/%.1f' % (
        c[3], c[2][0], c[2][1], c[2][2], lid, off, x.f32(c[1] + 0xFC), x.f32(c[1] + 0x100))


def props(x, types=None):
    """Active props: (prop, prop type, obj, obj type, (x, y, z))."""
    out = []
    p = x.u32(PROPS)
    n = 0
    while p and n < 5000:
        t = x.u8(p)
        if t in (1, 2, 4):
            o = x.u32(p + 8)
            if o and (types is None or x.u8(o + 3) in types):
                out.append((p, t, o, x.u8(o + 3), (x.f32(p + 12), x.f32(p + 16), x.f32(p + 20))))
        p = x.u32(p + 40)
        n += 1
    return out


def pickups(x):
    out = []
    for p, t, o, ot, pos in props(x, (4, 7, 8, 20, 21)):
        w = x.u8(o + 0x80) if ot == 8 else None
        out.append((p, o, ot, w, tuple(round(v) for v in pos), x.u32(o + 8)))
    return out


def inv(x, i):
    p = player(x, i)
    head = x.u32(p + 4744)
    e, out = head, []
    for _ in range(80):
        if not e:
            break
        t, v = x.u32(e), x.u32(e + 4)
        out.append(('w%d%s' % (v, ':' + W[v] if v in W else '')) if t == 1 else 'p%08X' % v if t == 2 else 't%d:%d' % (t, v))
        e = x.u32(e + 12)
        if e == head:
            break
    return out


def hand(x, i):
    return x.u32(player(x, i) + 2344)


def ammo(x, i):
    p = player(x, i)
    return [x.u32(p + 4580 + 4 * k) for k in range(30)]


def health(x, i):
    p = player(x, i)
    return x.f32(p + 484), x.u32(p + 480)


def alive_chrs(x):
    return sum(1 for c in chrs(x) if c[3] not in (4, 5))


def objective_line(P):
    a = (P.log_lines('COOPA', 'GECOOP objectives: status', 1) or ['-'])[0]
    b = (P.log_lines('COOPB', 'objectives from the host', 1) or ['-'])[0]
    return 'host[%s] guest[%s]' % (a, b)


def tagged(P, n):
    """{tag: (obj, type, model, pad, prop, (x, y, z))} from the guest's log (list_tags sent here)."""
    import re
    P.g.send('CVAR=ge_coop_test_list_tags=%d' % n)
    time.sleep(1.5)
    out = {}
    for l in P.log_lines('COOPB', 'test: tag', 400):
        m = re.search(r'tag (\d+) object ([0-9A-F]+) type (\d+) model (-?\d+) pad (-?\d+) prop ([0-9A-F]+) at \((-?\d+), (-?\d+), (-?\d+)\)', l)
        if m:
            t = int(m.group(1))
            out[t] = (int(m.group(2), 16), int(m.group(3)), int(m.group(4)), int(m.group(5)), int(m.group(6), 16),
                      (int(m.group(7)), int(m.group(8)), int(m.group(9))))
    return out


def guns_at(P, who, x, z, y=None):
    """The copy `who` (0 host, 1 guest) turns to a point."""
    g = P.xs[who]
    b = bpos(g, who)
    turn_to(g, who, yaw_to(b[0], b[2], x, z), tol=2.0)
    if y is not None:
        aim_up(g, who, (x, y, z))


def fine_turn(g, i, tx, tz, tol=1.0):
    """Close heading loop for shooting (small stick steps near the target)."""
    for _ in range(80):
        b = bpos(g, i)
        want = yaw_exact(b[0], b[2], tx, tz)
        e = (want - yaw(g, i) + 540) % 360 - 180
        if abs(e) < tol:
            return True
        mag = 24000 if abs(e) > 30 else (13000 if abs(e) > 5 else 9500)
        g.send('R=%d,0,%d' % (mag if e > 0 else -mag, 3 if abs(e) > 30 else 1))
        time.sleep(0.12)
    return False


def yaw_exact(fx, fz, tx, tz):
    return math.degrees(math.atan2(-(tx - fx), tz - fz)) % 360


def shoot_at(P, who, pos, shots=2, wait=1.0):
    """The Bond on copy `who` aims at pos (x, y, z) with the look stick and fires."""
    g = P.xs[who]
    fine_turn(g, who, pos[0], pos[2])
    aim_up(g, who, pos)
    fine_turn(g, who, pos[0], pos[2], tol=0.8)
    g.send('FIRE=%d' % shots)
    time.sleep(wait)


AVOID = set()   # pads no script may put a Bond on (exit rooms)


def _near_pads(x, pos, rmin=80, rmax=700, dy=150, n=6):
    return [p[1] for p in pads_near(x, pos[0], pos[2], rmin, rmax, y=pos[1], dy=dy)][:n]


def near_pads(x, pos, *a, **k):
    return [p for p in _near_pads(x, pos, *a, **k) if p not in AVOID]


def crashed(P):
    import glob
    out = []
    for c in ('COOPA', 'COOPB'):
        f = sorted(glob.glob(P.M + c + '/logs/*.log'), key=os.path.getmtime)[-1]
        t = open(f, encoding='utf-8', errors='replace').read()
        out.append((c, t.count('Game crashed'), t.count('[warn') + t.count('GECOOP warn')))
    return out


def ending(P, secs=60, shots=()):
    """Watch the end of the mission on both PCs: camera modes, match state, menu, stage."""
    t0 = time.time()
    last = None
    k = 0
    while time.time() - t0 < secs:
        s = (P.h.u32(CAM), P.g.u32(CAM), P.h.u32(MATCH), P.g.u32(MATCH), P.h.menu(), P.g.menu(), P.h.stage(), P.g.stage())
        if s != last:
            say('cam %d/%d match %d/%d menu %d/%d stage %d/%d' % s)
            last = s
        t = time.time() - t0
        if k < len(shots) and t >= shots[k]:
            P.shot('end%d' % k)
            k += 1
        if s[4] in (13, 14) and s[5] in (13, 14) and s[6] == 90 and s[7] == 90:
            time.sleep(3)
            P.shot('debrief')
            return True
        time.sleep(0.25)
    return False


# ---- exact turning (measured 2026-12-23: degrees a poll at each stick value), much faster than the closed loops above
_YAW = [(9000, 0.03), (9500, 0.0525), (10500, 0.09), (11000, 0.118), (12000, 0.168), (13000, 0.23), (14000, 0.304), (16000, 0.479), (18000, 0.69), (20000, 0.95),
        (22000, 1.242), (24000, 1.573), (26000, 1.95), (28000, 2.36), (30000, 2.81), (31500, 3.17), (32767, 3.5)]
_PIT = _YAW


def _mag(table, deg):
    if deg <= table[0][1]:
        return 0
    for (m0, d0), (m1, d1) in zip(table, table[1:]):
        if deg <= d1:
            return int(m0 + (m1 - m0) * (math.sqrt(deg) - math.sqrt(d0)) / (math.sqrt(d1) - math.sqrt(d0)))
    return table[-1][0]


def _spin(table, e):
    """[(stick, polls)] for a turn of e degrees."""
    s = 1 if e > 0 else -1
    e = abs(e)
    full = table[-1][1]
    n = int(e / full)
    out = [(s * 32767, n)] if n else []
    m = _mag(table, e - n * full)
    if m:
        out.append((s * m, 1))
    return out


def snap(g, i, tx, ty, tz, rounds=5, up=0.0):
    """Turn and tilt this copy's Bond onto a point, open loop, checked `rounds` times. Returns the error left (degrees)."""
    e = p = 99
    for r in range(rounds):
        ex, ey, ez = eye(g, i)
        e = (yaw_exact(ex, ez, tx, tz) - yaw(g, i) + 540) % 360 - 180
        p = math.degrees(math.atan2(ty - ey, math.hypot(tx - ex, tz - ez))) + up - pitch(g, i)
        if abs(e) < 0.4 and abs(p) < 0.5:
            break
        n = max(1, int(math.ceil(max(abs(e), abs(p)) / 3.5)))  # one press for both axes (presses are 165 ms apart)
        my, mp = _mag(_YAW, abs(e) / n), _mag(_YAW, abs(p) / n)
        while my * my + mp * mp > 32700 ** 2:  # the stick is clamped to a circle
            n += 1
            my, mp = _mag(_YAW, abs(e) / n), _mag(_YAW, abs(p) / n)
        words = ['R=%d,%d,%d' % (my if e > 0 else -my, mp if p > 0 else -mp, n)]
        y0, p0 = yaw(g, i), pitch(g, i)
        g.send(*words)  # the game reads the pipe every 100 ms
        t0 = tc = time.time()
        moved = False
        gap = 0.0  # the longest wait between two changes: at a low frame rate the turn comes in slow steps
        while time.time() - t0 < 6:
            y1, p1 = yaw(g, i), pitch(g, i)
            if (y1, p1) != (y0, p0):
                if moved:
                    gap = max(gap, time.time() - tc)
                moved, y0, p0, tc = True, y1, p1, time.time()
            if time.time() - tc > (max(0.09, 2.5 * gap) if moved else 2.0):
                break
            time.sleep(0.008)
    ex, ey, ez = eye(g, i)
    return (yaw_exact(ex, ez, tx, tz) - yaw(g, i) + 540) % 360 - 180, \
        math.degrees(math.atan2(ty - ey, math.hypot(tx - ex, tz - ez))) + up - pitch(g, i)


ALLIES = {}  # body: name, not to be shot


def hostile(x, c, allies):
    return c[3] not in (4, 5) and x.u8(c[1] + 15) not in allies   # chrs() holds no Bonds; a spawned guard's number on the guest is 5042 up


def chrnum(x, c):
    return struct.unpack('>h', x.read(c[1], 2))[0]


def onscreen(g, prop):
    return bool(g.u8(prop + 1) & 2)


def ally_in_line(g, who, pos, width=55):
    """Is a chr of ALLIES near the line of fire (and not far behind the target)?"""
    ex, ey, ez = eye(g, who)
    dx, dz = pos[0] - ex, pos[2] - ez
    n = math.hypot(dx, dz) or 1
    for c in chrs(g):
        if g.u8(c[1] + 15) in ALLIES and c[3] not in (4, 5):
            ax, az = c[2][0] - ex, c[2][2] - ez
            along = (ax * dx + az * dz) / n
            if -20 < along < n + 200 and abs(ax * dz - az * dx) / n < width:
                return True
    return False


def shoot_chr(P, who, c, shots=2, need_view=False):
    """The Bond of copy `who` aims at a chr (as this copy shows it) and fires. False: not in view (nothing fired)."""
    g = P.xs[who]
    pos = (g.f32(c[0] + 12), g.f32(c[0] + 16), g.f32(c[0] + 20))
    snap(g, who, pos[0], pos[1], pos[2], rounds=1)
    if need_view:
        time.sleep(0.05)
        if not onscreen(g, c[0]):
            return False
        pos = (g.f32(c[0] + 12), g.f32(c[0] + 16), g.f32(c[0] + 20))
        snap(g, who, pos[0], pos[1], pos[2], rounds=1)
    if ally_in_line(g, who, pos):
        return False
    if hand(g, who) in (8, 10, 11, 12, 13, 14, 15, 16):  # automatic: hold the trigger
        g.send('FIRE=%d' % (6 * shots))
        time.sleep(0.2 * shots)
    else:
        g.send('FIRE=%d' % shots)
        time.sleep(0.22 * shots + 0.1)
    return True


def fight(P, who, secs, allies=(), rng=1500, stop=None, verbose=True, dy=250):
    """Shoot every hostile chr within range, nearest first, for `secs` seconds (chrs read on this copy)."""
    g = P.xs[who]
    t0 = time.time()
    kills, shots, tried = 0, 0, {}
    while time.time() - t0 < secs:
        if stop and stop():
            break
        b = bpos(g, who)
        cs = [(d2(c[2], b), c) for c in chrs(g) if hostile(g, c, allies) and abs(c[2][1] - b[1]) < dy]
        cs = sorted([(d + 400 * tried.get(c[0], 0), d, c) for d, c in cs if d < rng], key=lambda t: t[0])
        if not cs:
            time.sleep(0.3)
            continue
        c = cs[0][2]
        hc = P.h.u32(c[0] + 8)
        dm = P.h.f32(hc + 0xFC) if hc else 0
        if shoot_chr(P, who, c, need_view=True):
            shots += 2
        if (P.h.f32(hc + 0xFC) if hc else 0) <= dm:
            tried[c[0]] = tried.get(c[0], 0) + 1
        if g.u8(c[1] + 7) in (4, 5):
            kills += 1
            tried.pop(c[0], None)
    if verbose:
        say('fight by', NAME[who], '%d shots, %d kills in %.0f s' % (shots, kills, time.time() - t0))
    return kills


def shoot_obj(P, who, obj, pos, pads, volleys=5, up=0.0, name='', shots=3):
    """The Bond of copy `who` shoots an object from these pads until it is destroyed on the host. A volley without
    damage makes the next one aim a little lower / higher; one that hurt keeps the aim (and gives the pad more volleys)."""
    x = P.xs[who]
    for pad in pads:
        if destroyed(P.h, obj):
            break
        warp(x, pad, face=(pos[0], pos[2]))
        d0, k, left, off = P.h.f32(obj + 112), 0, volleys, 0.0
        offs = [0.0, -0.8, -1.5, 0.8]
        oi = 0
        while left > 0 and k < 14:
            e = snap(x, who, *pos, up=up + off)
            x.send('FIRE=%d' % shots)
            time.sleep(0.9)
            k += 1
            left -= 1
            d = P.h.f32(obj + 112)
            if destroyed(P.h, obj):
                break
            if d > d0:
                left = max(left, 3)
            else:
                oi += 1
                off = offs[oi % len(offs)]
            d0 = d
        say(name, 'pad', pad, 'volleys', k, 'aim error %.1f %.1f' % e, 'off %.1f' % off, 'damage', [round(y.f32(obj + 112), 1) for y in P.xs], 'destroyed', [destroyed(y, obj) for y in P.xs])
    time.sleep(0.8)
    return tuple(destroyed(y, obj) for y in P.xs)


def is_dead(x, num):
    c = chr_by_num(x, num)
    return not c or c[3] in (4, 5)


def hunt(P, who, nums, secs=90, rng=700, dy=260, rmin=100, quiet=False):
    """The Bond of copy `who` goes from pad to pad and shoots these chrs (setup chr numbers) until the host has them dead."""
    x = P.xs[who]
    t0 = time.time()
    for rnd in range(5):
        for n in nums:
            for k in range(5):
                c = chr_by_num(x, n)
                if is_dead(P.h, n) or not c or time.time() - t0 > secs:
                    break
                pads = near_pads(x, c[2], rmin, rng, dy=dy, n=10)
                if not pads:
                    break
                warp(x, pads[(k + rnd) % len(pads)], face=(c[2][0], c[2][2]))
                for v in range(5):
                    c = chr_by_num(x, n)
                    if not c or is_dead(P.h, n) or not shoot_chr(P, who, c, shots=3, need_view=True):
                        break
        left = [n for n in nums if not is_dead(P.h, n)]
        if not left or time.time() - t0 > secs:
            break
    if quiet:
        return left
    time.sleep(0.5)
    say('hunt by', NAME[who], 'left alive', left, 'dead on each PC', [[n for n in nums if is_dead(y, n)] for y in P.xs], 'in %.0f s' % (time.time() - t0))
    return left


def door_text(P, obj):
    """A door object on both PCs: how far open (of its travel), locked, open state."""
    return ' / '.join('%s open %.2f lock %d flags2 %08X' % (n, x.f32(obj + 0xB4), x.u32(obj + 0x9C), x.u32(obj + 12)) for x, n in ((P.h, 'host'), (P.g, 'guest')))


def look_at_chr(P, who, body):
    x = P.xs[who]
    c = find_body(x, body)
    if c:
        snap(x, who, *c[2])


def step(x, n=15):
    """A step forward and back (a script's room check sees the Bond move in)."""
    x.send('L=0,32767,%d' % n)
    time.sleep(0.6)
    x.send('L=0,-32767,%d' % n)
    time.sleep(0.6)


def floor_guns(x, weapons=None):
    return [(p, x.u8(o + 0x80), pos) for p, t, o, ot, pos in props(x, (8,)) if t in (1, 4) and (weapons is None or x.u8(o + 0x80) in weapons)]


def collect(P, who, weapons=(10, 8), want=150, slot=1, secs=60):
    """The Bond of copy `who` walks over guns lying on the floor until it holds `want` rounds (ammo slot 1 = 9 mm)."""
    x = P.xs[who]
    t0 = time.time()
    n = 0
    tried = set()
    while time.time() - t0 < secs and ammo(x, who)[slot] < want:
        b = bpos(x, who)
        fg = sorted([(d2(f[2], b), f) for f in floor_guns(x, weapons) if f[0] not in tried], key=lambda t: t[0])
        if not fg:
            break
        p, w, pos = fg[0][1]
        tried.add(p)
        pads = near_pads(x, pos, 0, 700, dy=260, n=3)
        if fg[0][0] > 350 and pads:
            warp(x, pads[0], face=(pos[0], pos[2]))
        walk_to(x, who, pos[0], pos[2], near=20, steps=14, done=lambda: not any(f[0] == p for f in floor_guns(x)))
        n += not any(f[0] == p for f in floor_guns(x))
    say('collected', n, 'guns by', NAME[who], inv(x, who), 'ammo', ammo(x, who)[:4], 'in %.0f s' % (time.time() - t0))
    return n


def mines_of(x, weapon=29):
    return [(p, pos) for p, t, o, ot, pos in props(x, (8,)) if x.u8(o + 0x80) == weapon]


def mine_obj(P, who, pos, pads, weapon=29, near=170, name='', prop=None):
    """The Bond of copy `who` throws one mine at a point from these pads until one sits within 150 units of it on both PCs."""
    x = P.xs[who]
    if not hold(x, who, weapon, 'Y'):
        say(name, 'no mine in hand', inv(x, who))
        return False
    for pad in pads:
        n0 = set(p for p, _ in mines_of(x, weapon))
        warp(x, pad, face=(pos[0], pos[2]))
        if d2(bpos(x, who), pos) > near + 40:
            walk_to(x, who, pos[0], pos[2], near=near, steps=10)
        e = snap(x, who, *pos)
        x.send('FIRE=1')
        time.sleep(2.2)
        new = [q for p, q in mines_of(x, weapon) if p not in n0]
        ok = [q for q in new if d2(q, pos) < 300]   # near enough for its blast
        if prop:  # a mine that hits the object itself hangs on it (a child prop, not in the list of loose ones)
            stuck = [[c for c in children(y, prop) if c[2] == weapon] for y in P.xs]
            say(name, 'stuck on it', [len(q) for q in stuck])
            ok = ok or stuck[who] or not new   # no loose mine: it hangs on the object or on something beside it
        say(name, 'mine from pad', pad, 'dist %.0f' % d2(bpos(x, who), pos), 'lands', [[round(v) for v in q] for q in new], 'mines', [len(mines_of(y, weapon)) for y in P.xs], 'left', ammo(x, who)[AMMO_OF[weapon]])
        if ok:
            return True
    return False


AMMO_OF = {29: 7, 28: 8, 27: 9, 26: 5}


def still(x, i, secs=8):
    """Wait until this Bond neither moves nor turns (its queued presses have run out)."""
    t = tc = time.time(); last = None
    while time.time() - tc < 0.45 and time.time() - t < secs:
        b = bpos(x, i); s = (yaw(x, i), pitch(x, i), b[0], b[2])
        if last is None or abs(s[0] - last[0]) > 0.6 or abs(s[1] - last[1]) > 0.6 or abs(s[2] - last[2]) + abs(s[3] - last[3]) > 4:
            last, tc = s, time.time()
        time.sleep(0.04)


def settle(P, secs=100):
    """Wait until both Bonds stand still and stop turning: presses left in a copy's input queue have run out."""
    for x, i in P.xi():
        t = tc = time.time()
        last = None
        while time.time() - tc < 1.2 and time.time() - t < secs:
            s = (yaw(x, i), pitch(x, i))  # small wobbles are hits from guards, not presses
            if last is None or abs(s[0] - last[0]) > 0.6 or abs(s[1] - last[1]) > 0.6:
                last, tc = s, time.time()
            time.sleep(0.05)
        say('queue empty', NAME[i], 'after %.1f s' % (time.time() - t))


def top_up(P, slot=1, want=300):
    """Test shortcut: fill both Bonds' spare rounds of one ammo type (memory of our own test copies)."""
    from poke import Poker
    for x, i in P.xi():
        if ammo(x, i)[slot] < want // 2:
            if not hasattr(x, '_poke'):
                x._poke = Poker(x)
            x._poke.w32(player(x, i) + 4580 + 4 * slot, want)


# ---- added for Surface 2 / Depot / Facility
def body_text(y, i):
    """One Bond's body on one PC: place, action, hidden bits, fade (255 = solid), dead word."""
    pl = player(y, i); pr = y.u32(pl + 428); c = y.u32(pr + 8)
    return 'B%d (%.0f, %.0f, %.0f) act %d hidden %X fade %d dead %d' % (i, *bpos(y, i), y.u8(c + 7), y.u32(c + 0x14), y.u8(c + 12), y.u32(pl + 480))


def shown_chrs(y):
    """The chrs a closing scene shows on this PC: (body, action, place), hidden ones left out."""
    return sorted((y.u8(c[1] + 15), c[3], tuple(round(v) for v in c[2])) for c in chrs(y) if not y.u32(c[1] + 0x14) & 0x400)


def scene_watch(P, stage, every=1.0, pics=(0.7, 2.0, 3.5, 5.0, 6.5, 8.0, 10.0, 12.0, 14.0, 17.0), extra=None):
    """Thread: from camera mode 7 on, both Bonds' bodies, camera modes and the shown chrs on both PCs, and pictures."""
    import threading

    def run():
        T = None; last = 0; k = 0
        try:
            while P.h.stage() == stage or P.g.stage() == stage:
                if T is None and 7 in (P.h.u32(CAM), P.g.u32(CAM)):
                    T = time.time(); say('scene starts: camera', P.h.u32(CAM), P.g.u32(CAM))
                if T:
                    t = time.time() - T
                    if time.time() - last > every:
                        last = time.time()
                        print('   scene %4.1f s cam %d/%d host PC %s | guest PC %s' % (t, P.h.u32(CAM), P.g.u32(CAM), body_text(P.h, 0), body_text(P.g, 1)), extra() if extra else '', flush=True)
                        a, b = shown_chrs(P.h), shown_chrs(P.g)
                        print('          shown chrs host %d %s | guest %d %s' % (len(a), a[:5], len(b), b[:5]), flush=True)
                    if k < len(pics) and t >= pics[k]:
                        P.shot('scene%d' % k); k += 1
                time.sleep(0.1)
        except Exception as e:
            print('   scene watch ended:', e, flush=True)
    th = threading.Thread(target=run, daemon=True); th.start()
    return th


def rooms(P, note=''):
    """The lead's check: lists of the props in each room, both PCs must say 'left over 0'."""
    import subprocess, os
    r = subprocess.run([sys.executable, '-I', os.path.join(sys.argv[1], 'roomlist.py'), P.M.rstrip('/')], capture_output=True, text=True)
    say('room lists', note); print((r.stdout + r.stderr[-300:]).rstrip(), flush=True)


def revive(P, tries=6):
    """START for a Bond who is down on his PC. Returns True when both are up."""
    for k in range(tries):
        down = [(x, i) for x, i in P.xi() if health(x, i)[1]]
        if not down:
            return True
        say('down:', [NAME[i] for _, i in down], 'START')
        for x, _ in down:
            x.send('START')
        time.sleep(3.5)
    return False


def god(P, on=True):
    for x in P.xs:
        x.send('CVAR=ge_coop_test_god=' + ('true' if on else 'false'))
    time.sleep(0.3)


def die(P, who):
    """This Bond's god mode off, HARM=2, respawn by START, god back on. The other Bond keeps his."""
    x = P.xs[who]; o = (P.g, P.h)[who]
    say('before the death', inv(x, who), ammo(x, who)[:10])
    x.send('CVAR=ge_coop_test_god=false'); time.sleep(0.6); x.send('HARM=2'); time.sleep(6)
    say('dead: own PC', health(x, who), 'other PC', health(o, who))
    for k in range(6):
        if health(x, who)[1] == 0:
            break
        x.send('START'); time.sleep(3.5)
    x.send('CVAR=ge_coop_test_god=true')
    say('respawned after START x%d' % k, health(x, who), 'other PC', health(o, who), [round(v) for v in bpos(x, who)], inv(x, who), ammo(x, who)[:10])


def logs_check(P):
    """Crashes and lines worth a look in both newest logs."""
    import glob
    for c in ('COOPA', 'COOPB'):
        f = sorted(glob.glob(P.M + c + '/logs/*.log'), key=os.path.getmtime)[-1]
        t = open(f, encoding='utf-8', errors='replace').read()
        say(c, os.path.basename(f), 'crashed', t.count('Game crashed'), 'model has no file', t.count('has no file, asked at'), 'saved', t.count("recorded in this PC's save"),
            'respawns', t.count('GECOOP respawn player'))


def wait_scene(P, secs):
    """True once either PC is in the closing scene or the match is over."""
    t = time.time()
    while time.time() - t < secs:
        if 7 in (P.h.u32(CAM), P.g.u32(CAM)) or P.h.u32(MATCH) >= 8:
            return True
        time.sleep(0.1)
    return False


def door_watch(P, stage, obj):
    """Thread: in the closing scene, a line whenever a door starts to move, turns round or stops on either PC (host/guest open amount)."""
    import threading

    def run():
        T = None; last = [None, None]; d0 = [0, 0]
        try:
            while P.h.stage() == stage and P.g.stage() == stage:
                if T is None and 7 in (P.h.u32(CAM), P.g.u32(CAM)):
                    T = time.time()
                if T:
                    v = [P.h.f32(obj + 0xB4), P.g.f32(obj + 0xB4)]
                    for i in (0, 1):
                        d = 0 if last[i] is None or abs(v[i] - last[i]) < 0.002 else (1 if v[i] > last[i] else -1)
                        if last[i] is not None and d != d0[i]:
                            print('   door %5.2f s %s PC %s at %.2f (host %.2f guest %.2f) match %d/%d' % (time.time() - T, ('host', 'guest')[i], {1: 'opens', -1: 'closes', 0: 'stands'}[d], v[i], v[0], v[1], P.h.u32(MATCH), P.g.u32(MATCH)), flush=True)
                        d0[i] = d; last[i] = v[i]
                time.sleep(0.06)
        except Exception as e:
            print('   door watch ended:', e, flush=True)
    th = threading.Thread(target=run, daemon=True); th.start()
    return th


def together(P, secs=12, near=60):
    """After a warp the other PC's copy of that Bond glides after him (about 1400 units a second): wait until both PCs have
    both Bonds in the same place. Prints and returns whether they are."""
    t = time.time(); d = [9e9, 9e9]
    while time.time() - t < secs:
        d = []
        for i in (0, 1):
            a, b = bpos(P.h, i), bpos(P.g, i)
            d.append(math.dist(a, b))
        if max(d) < near:
            break
        time.sleep(0.1)
    say('Bonds together on both PCs' if max(d) < near else 'Bonds NOT together', 'apart [host Bond, guest Bond] %s' % [round(v) for v in d], 'after %.1f s' % (time.time() - t))
    return max(d) < near


def walk_to(g, i, x, z, near=40, steps=40, done=None):
    """objlib's walk_to without its queue: that one sends a turn every 0.15 s though the game takes 0.2 s for each, so the
    turns pile up and swing. Here one measured turn (snap), then one push forward, waited for."""
    best, stuck = 1e9, 0
    for _ in range(steps):
        if done and done():
            return True
        b = bpos(g, i)
        d = math.hypot(x - b[0], z - b[2])
        if d < near:
            return True
        if d < best - 5:
            best, stuck = d, 0
        else:
            stuck += 1
            if stuck >= 4:
                return False
        snap(g, i, x, eye(g, i)[1], z, rounds=3)
        n = 20 if d > 120 else 8
        g.send('L=0,32767,%d' % n)
        time.sleep(n / 60.0 + 0.25)
    return False


# ======================================================================= any number of copies (2 to 4), 2026-12-23
def wait_fp(P, secs=150):
    t0 = time.time()
    while time.time() - t0 < secs and not all(x.u32(CAM) == 4 for x in P.xs):
        time.sleep(0.3)
    time.sleep(1.5)
    say('first person:', [x.u32(CAM) for x in P.xs], 'stage', [x.stage() for x in P.xs], 'copies', P.n)


def flags(P):
    return 'flags ' + '/'.join('%X' % x.u32(STAGE_FLAGS) for x in P.xs)


def logfile(P, folder):
    import glob
    return sorted(glob.glob(P.M + folder + '/logs/*.log'), key=os.path.getmtime)[-1]


def crashed(P):
    out = []
    for c in P.folders():
        t = open(logfile(P, c), encoding='utf-8', errors='replace').read()
        out.append((c, t.count('Game crashed'), t.count('[warn') + t.count('GECOOP warn')))
    return out


def logs_check(P):
    """Crashes and lines worth a look in every copy's newest log."""
    for c in P.folders():
        f = logfile(P, c); t = open(f, encoding='utf-8', errors='replace').read()
        say(c, os.path.basename(f), 'crashed', t.count('Game crashed'), 'model has no file', t.count('has no file, asked at'), 'saved', t.count("recorded in this PC's save"),
            'respawns', t.count('GECOOP respawn player'))
        for l in t.splitlines():
            if re.search(r'closing scene is over|mission over|the mission is |debrief: mission|ended the level|level.s end asked', l) and 'GECOOP' in l:
                print('      ', l[12:24], l.split('GECOOP', 1)[1][:170], flush=True)


def ending(P, secs=60, shots=()):
    """Watch the end of the mission on every PC: camera modes, match state, menu, stage."""
    t0 = time.time(); last = None
    while time.time() - t0 < secs:
        s = tuple(tuple(v) for v in ([x.u32(CAM) for x in P.xs], [x.u32(MATCH) for x in P.xs], [x.menu() for x in P.xs], [x.stage() for x in P.xs]))
        if s != last:
            say('cam %s match %s menu %s stage %s' % tuple('/'.join(str(q) for q in v) for v in s)); last = s
        if all(m in (13, 14) for m in s[2]) and all(q == 90 for q in s[3]):
            time.sleep(3); P.shot('debrief')
            return True
        time.sleep(0.25)
    return False


def door_text(P, obj):
    return ' / '.join('%s open %.2f lock %X' % (NAME[i], x.f32(obj + 0xB4), x.u32(obj + 0x9C)) for x, i in P.xi())


def where(P, note=''):
    """Every Bond's place on every PC, and how far the farthest copy is from his own PC's."""
    say('who is where', note)
    for i in range(P.n):
        own = bpos(P.xs[i], i); ds = [math.dist(own, bpos(x, i)) for x in P.xs]
        print('        Bond %d (%s) own PC (%.0f, %.0f, %.0f), the copies are off by %s; health/dead %s' % (i, NAME[i], *own, [round(d) for d in ds], [(round(health(x, i)[0], 2), health(x, i)[1]) for x in P.xs]), flush=True)


def together(P, secs=12, near=60):
    """Wait until every PC has every Bond where his own PC has him (after a warp the copies glide after him)."""
    t = time.time(); d = [9e9]
    while time.time() - t < secs:
        d = [max(math.dist(bpos(P.xs[i], i), bpos(x, i)) for x in P.xs) for i in range(P.n)]
        if max(d) < near: break
        time.sleep(0.1)
    say('Bonds together on every PC' if max(d) < near else 'Bonds NOT together', 'off by', [round(v) for v in d], 'after %.1f s' % (time.time() - t))
    return max(d) < near


def compare(P, note=''):
    """The lead's list: status, flags, living chrs, room lists, who is where."""
    P.report(note); say('living chrs', [alive_chrs(x) for x in P.xs]); where(P); rooms(P, note)


def die(P, who):
    """This Bond's god mode off, HARM=2, respawn by START, god back on. The others keep theirs."""
    x = P.xs[who]
    say(NAME[who], 'before the death', inv(x, who), 'ammo', ammo(x, who)[:10])
    x.send('CVAR=ge_coop_test_god=false'); time.sleep(0.6); 
    for n in range(8):   # a hit still fading makes the game ignore the next one: again until he is dead
        x.send('HARM=2'); time.sleep(0.9)
        if health(x, who)[1]: break
    time.sleep(5)
    say('dead on each PC', [health(y, who) for y in P.xs], 'match', [y.u32(MATCH) for y in P.xs])
    k = 0
    for k in range(6):
        if health(x, who)[1] == 0: break
        x.send('START'); time.sleep(3.5)
    x.send('CVAR=ge_coop_test_god=true')
    say(NAME[who], 'respawned after START x%d' % k, [health(y, who) for y in P.xs], [round(v) for v in bpos(x, who)], inv(x, who), 'ammo', ammo(x, who)[:10])


def wait_scene(P, secs):
    t = time.time()
    while time.time() - t < secs:
        if any(x.u32(CAM) == 7 or x.u32(MATCH) >= 8 for x in P.xs): return True
        time.sleep(0.1)
    return False


def scene_watch(P, stage, every=1.0, pics=(0.7, 2.0, 3.5, 5.0, 6.5, 8.0, 10.0, 12.0, 14.0, 17.0), extra=None):
    """Thread: from camera mode 7 on, each PC's own Bond's body, when each PC's scene starts and stops, the shown chrs, and pictures."""
    import threading

    def run():
        T = None; last = 0; k = 0; began = {}; gone = {}
        try:
            while any(x.stage() == stage for x in P.xs):
                now = time.time()
                for x, i in P.xi():
                    c = x.u32(CAM)
                    if c == 7 and i not in began: began[i] = now; say(NAME[i], "PC: scene starts")
                    if i in began and i not in gone and (c != 7 or x.stage() != stage): gone[i] = now; say(NAME[i], 'PC: scene gone after %.2f s, camera %d stage %d match %d' % (now - began[i], c, x.stage(), x.u32(MATCH)))
                if T is None and began: T = now
                if T:
                    t = now - T
                    if now - last > every:
                        last = now
                        print('   scene %4.1f s cam %s match %s | %s %s' % (t, '/'.join(str(x.u32(CAM)) for x in P.xs), '/'.join(str(x.u32(MATCH)) for x in P.xs), ' | '.join('%s PC %s' % (NAME[i], body_text(x, i)) for x, i in P.xi()), extra() if extra else ''), flush=True)
                        print('          shown chrs', [shown_chrs(x)[:4] for x in P.xs], flush=True)
                    if k < len(pics) and t >= pics[k]:
                        P.shot('scene%d' % k); k += 1
                time.sleep(0.05)
        except Exception as e:
            print('   scene watch ended:', repr(e), flush=True)
    th = threading.Thread(target=run, daemon=True); th.start()
    return th


def door_watch(P, stage, obj):
    """Thread: in the closing scene, a line whenever a door starts to move, turns round or stops on any PC."""
    import threading

    def run():
        T = None; last = [None] * P.n; d0 = [0] * P.n
        try:
            while any(x.stage() == stage for x in P.xs):
                if T is None and any(x.u32(CAM) == 7 for x in P.xs): T = time.time()
                if T:
                    v = [x.f32(obj + 0xB4) if x.stage() == stage else None for x in P.xs]
                    for i in range(P.n):
                        if v[i] is None: continue
                        d = 0 if last[i] is None or abs(v[i] - last[i]) < 0.002 else (1 if v[i] > last[i] else -1)
                        if last[i] is not None and d != d0[i]:
                            print('   door %5.2f s %s PC %s at %.2f (all %s) match %s' % (time.time() - T, NAME[i], {1: 'opens', -1: 'closes', 0: 'stands'}[d], v[i], ['%.2f' % q if q is not None else '-' for q in v], '/'.join(str(x.u32(MATCH)) for x in P.xs)), flush=True)
                        d0[i] = d; last[i] = v[i]
                time.sleep(0.06)
        except Exception as e:
            print('   door watch ended:', repr(e), flush=True)
    th = threading.Thread(target=run, daemon=True); th.start()
    return th
