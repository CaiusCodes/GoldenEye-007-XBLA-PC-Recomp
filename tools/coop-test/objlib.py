# Shared helpers for the co-op objective tests (objdam.py and others): objectives, stage flags,
# tagged objects, pads near a point, moving a Bond (test cvar ge_coop_test_warp_pad) and facing a point.
import math, time

OBJ_PTRS = 0x82F1FC94      # the objectives' setup records
OBJ_MAX = 0x82424BB8       # the last objective's index
STAGE_FLAGS = 0x83062BC4   # the level script's objective flags
PADS = 0x82F303B8          # [pad table]: 44-byte pads, +0 position, +40 floor tile
PROPS = 0x82F3038C         # [prop list]: +0 type, +4/+8 object, +12 position, +40 next
PLAYERS = 0x830CC800


def player(g, i):
    return g.u32(PLAYERS + 4 * i)


def bondpos(g, i):
    prop = g.u32(player(g, i) + 428)
    return g.f32(prop + 12), g.f32(prop + 16), g.f32(prop + 20)


def objectives(g):
    """[(index, text id, difficulty, [(type, arg), ...])] from the setup records."""
    out = []
    for i in range(g.s32(OBJ_MAX) + 1):
        rec = g.u32(OBJ_PTRS + 4 * i)
        words = [g.u32(rec + 4 * k) for k in range(40)]
        crit = []
        k = 4
        while k < len(words) and words[k] != 0x18:
            crit.append((words[k], words[k + 1]))
            k += 2
        out.append((words[1], words[2], words[3], crit))
    return out


def pads_near(g, x, z, rmin=0, rmax=600, y=None, dy=200):
    base = g.u32(PADS)
    out = []
    for k in range(6000):
        p = base + 44 * k
        if g.u32(p + 36) == 0:
            break
        px, py, pz = g.f32(p), g.f32(p + 4), g.f32(p + 8)
        d = math.hypot(px - x, pz - z)
        if rmin <= d <= rmax and (y is None or abs(py - y) <= dy) and g.u32(p + 40):
            out.append((d, k, px, py, pz))
    return sorted(out)


def pad_pos(g, k):
    p = g.u32(PADS) + 44 * k
    return g.f32(p), g.f32(p + 4), g.f32(p + 8)


def yaw_to(fx, fz, tx, tz):
    """The heading (player+596, degrees) that looks from (fx, fz) at (tx, tz): forward = (-sin, cos)."""
    return int(round(math.degrees(math.atan2(-(tx - fx), tz - fz)))) % 360


def warp(g, pad, face=None, turn=0):
    """Move this copy's Bond onto a pad, facing the point face=(x, z) if given (turn: degrees more)."""
    if face is not None:
        px, _, pz = pad_pos(g, pad)
        g.send('CVAR=ge_coop_test_warp_yaw=%d' % ((yaw_to(px, pz, face[0], face[1]) + turn) % 360))
    else:
        g.send('CVAR=ge_coop_test_warp_yaw=-1')
    time.sleep(0.3)
    g.send('CVAR=ge_coop_test_warp_pad=%d' % pad)
    time.sleep(0.8)


def pitch(g, i):
    return g.f32(player(g, i) + 612)  # degrees, up positive


def look_pitch(g, i, want, tol=0.8):
    """Tilt this copy's Bond's view to `want` degrees with the look stick (closed loop on player+612)."""
    for _ in range(60):
        e = want - pitch(g, i)
        if abs(e) < tol:
            return pitch(g, i)
        mag = 22000 if abs(e) > 8 else (14000 if abs(e) > 3 else 11000)
        g.send('R=0,%d,%d' % (mag if e > 0 else -mag, 2 if abs(e) > 8 else 1))
        time.sleep(0.15)
    return pitch(g, i)


def aim_at(g, i, x, y, z, eye=None):
    """Tilt the view toward a point (heading is set by warp's face=)."""
    bx, by, bz = bondpos(g, i)
    ey = by if eye is None else eye
    want = math.degrees(math.atan2(y - ey, math.hypot(x - bx, z - bz)))
    return look_pitch(g, i, want)


def children(g, prop):
    """The props attached to a prop (prop+36 list): [(prop, type, weapon number for a weapon prop)]."""
    out = []
    c = g.u32(prop + 36)
    n = 0
    while c and n < 32:
        t = g.u8(c)
        w = g.u8(g.u32(c + 8) + 128) if t == 4 and g.u32(c + 8) else None
        out.append((hex(c), t, w))
        c = g.u32(c + 40)
        n += 1
    return out


def yaw(g, i):
    return g.f32(player(g, i) + 596)


def turn_to(g, i, want, tol=6.0):
    """Turn this copy's Bond to heading `want` (degrees) with the look stick (+x turns right = +yaw)."""
    for _ in range(60):
        e = (want - yaw(g, i) + 540) % 360 - 180
        if abs(e) < tol:
            return True
        mag = 22000 if abs(e) > 30 else 12000
        g.send('R=%d,0,%d' % (mag if e > 0 else -mag, 3 if abs(e) > 30 else 1))
        time.sleep(0.15)
    return False


def walk_to(g, i, x, z, near=40, steps=40, done=None):
    """Walk this copy's Bond to (x, z) with the move stick (test pipe L=), turning as it goes.
    Stops when within `near`, when done() is true, or when it stops getting closer."""
    best, stuck = 1e9, 0
    for _ in range(steps):
        if done and done():
            return True
        bx, _, bz = bondpos(g, i)
        d = math.hypot(x - bx, z - bz)
        if d < near:
            return True
        if d < best - 5:
            best, stuck = d, 0
        else:
            stuck += 1
            if stuck >= 4:
                return False
        turn_to(g, i, yaw_to(bx, bz, x, z))
        g.send('L=0,32767,%d' % (20 if d > 120 else 8))
        time.sleep(0.45 if d > 120 else 0.25)
    return False


def destroyed(g, obj):
    return g.u8(obj + 2) & 0x80 != 0


def hold(g, i, weapon, button):
    """Press `button` (Y: guns, B: gadgets) until this copy's Bond holds `weapon`."""
    for _ in range(6):
        if g.u32(player(g, i) + 2344) == weapon:
            return True
        g.send(button)
        time.sleep(1.5)
    return g.u32(player(g, i) + 2344) == weapon


def eye(g, i):
    p = player(g, i)
    return g.f32(p + 1500), g.f32(p + 1504), g.f32(p + 1508)


def aim_up(g, i, target, up=0.0):
    """Tilt the view at target=(x, y, z) from the Bond's eye (degrees `up` more)."""
    ex, ey, ez = eye(g, i)
    return look_pitch(g, i, math.degrees(math.atan2(target[1] - ey, math.hypot(target[0] - ex, target[2] - ez))) + up,
                      tol=0.6)


class Pair:
    """A host (COOPA) and a guest (COOPB) copy in <mp-test dir>; pictures go to `shots` (holding winshot.py)."""

    def __init__(self, mp_test, shots=None, name='run'):
        import glob, os
        from rig import attach, find_pid
        self.M = mp_test.rstrip('/\\') + '/'
        self.shots, self.name = shots, name
        self.hp, self.gp = find_pid(self.M + 'COOPA'), find_pid(self.M + 'COOPB')
        self.h, self.g = attach(self.M + 'COOPA', self.hp), attach(self.M + 'COOPB', self.gp)

    def shot(self, what):
        import os, subprocess, sys
        if not self.shots:
            return
        for pid, who in ((self.hp, 'host'), (self.gp, 'guest')):
            subprocess.run([sys.executable, '-I', os.path.join(self.shots, 'winshot.py'), str(pid),
                            os.path.join(self.shots, '%s_%s_%s.png' % (self.name, what, who))], capture_output=True)

    def log_lines(self, folder, pattern, n=3):
        import glob, os
        f = sorted(glob.glob(self.M + folder + '/logs/*.log'), key=os.path.getmtime)[-1].replace('\\', '/')
        stem = os.path.basename(f).split('.')[0]  # a log of 5 MB goes on in a new file: ge_12.1.log is the older part of ge_12.log
        parts = sorted((q for q in glob.glob(self.M + folder + '/logs/' + stem + '.*log')), key=os.path.getmtime)
        lines = [l.split('GECOOP', 1)[-1].strip() for q in parts for l in open(q, encoding='utf-8', errors='replace') if pattern in l]
        return lines[-n:]

    def report(self, what):
        time.sleep(1.5)
        print('-- %s: script flags host %s guest %s' % (what, hex(self.h.u32(STAGE_FLAGS)), hex(self.g.u32(STAGE_FLAGS))))
        print('   host :', (self.log_lines('COOPA', 'GECOOP objectives: status', 1) or ['-'])[0])
        print('   guest:', (self.log_lines('COOPB', 'objectives from the host', 1) or ['-'])[0])

    def tag_obj(self, tag):
        """The object with this setup tag (send CVAR=ge_coop_test_list_tags=N to the guest first)."""
        for l in reversed(self.log_lines('COOPB', 'test: tag %d object' % tag, 5)):
            return int(l.split('object')[1].split()[0], 16)
        return 0

    def shoot(self, i, tag, pos, pads, tries=3):
        """The guest shoots the tagged object from these pads; falls back on the test command."""
        g, obj = self.g, self.tag_obj(tag)
        for pad in pads:
            if destroyed(g, obj):
                break
            warp(g, pad, face=(pos[0], pos[2]))
            aim_up(g, i, (pos[0], pos[1] + 12, pos[2]))
            for _ in range(tries):
                g.send('FIRE=2')
                time.sleep(2.2)
                if destroyed(g, obj):
                    return 'shot from pad %d' % pad
        if destroyed(g, obj):
            return 'already destroyed'
        g.send('CVAR=ge_coop_test_obj_tag=%d' % tag)
        time.sleep(2)
        return 'destroyed by the test command (no clear shot)'
