# l3lib.py: lane 3 helpers on top of objlib/natlib (who = 0 host, 1 guest)
import sys, time, math, os, threading
sys.path.insert(0, sys.argv[1])
from objlib import *
from natlib import *

CAM = 0x82F1F920
MATCH = 0x830878DC
MENU = 0x8272B35C


class Paced:
    """A copy whose send() waits until its last stick/button press has played out. The pipe plays presses one after another (hold + 8 polls
    of gap, ge_hooks.cpp:5736); loops that send faster fill the queue, and turning and walking then happen seconds late."""

    def __init__(self, game):
        self.__dict__['game'] = game
        self.__dict__['free'] = 0.0

    def __getattr__(self, k):
        return getattr(self.game, k)

    def __setattr__(self, k, v):
        setattr(self.game, k, v)

    def send(self, text):
        polls = 0
        for w in text.split():
            if w[:2] in ('L=', 'R=') and w.count(',') >= 1:
                v = w[2:].split(',')
                polls += (int(v[2]) if len(v) > 2 else 6) + 10
            elif w.isalpha() and w != 'WAIT':
                polls += 16
        if polls:
            time.sleep(max(0.0, self.free - time.time()))
        r = self.game.send(text)
        if polls:
            self.__dict__['free'] = time.time() + 0.06 + polls / 60.0
        return r


def turn_fast(g, i, want, tol=1.5):
    """objlib.turn_to with bigger, measured steps (L3.stick)."""
    for _ in range(25):
        e = (want - yaw(g, i) + 540) % 360 - 180
        if abs(e) < tol:
            return True
        s, n = L3.stick(None, e)
        g.send('R=%d,0,%d' % (s, n))
        time.sleep(0.14 + n / 60.0)
    return False


import objlib as _o
_o.turn_to = turn_to = turn_fast


class L3:
    def go(self, who, pts, near=45, secs=20, done=None, log=None):
        """Run through the points (x, z) with the move stick alone, steered relative to the view (no turning).
        True when the last one is reached; the places passed go to `log`."""
        x, t = self.x[who], time.time()
        for px, pz in pts:
            while True:
                if time.time() - t > secs or (done and done()):
                    return False
                me = bpos(x, who) if player(x, who) else (None,)
                if me[0] is None or x.u32(player(x, who) + 480):
                    return False
                dx, dz = px - me[0], pz - me[2]
                d = math.hypot(dx, dz)
                if log is not None:
                    log.append(tuple(round(c) for c in me))
                if d < near:
                    break
                a = math.radians(yaw(x, who))
                fwd, right = (-math.sin(a), math.cos(a)), (-math.cos(a), -math.sin(a))
                ly, lx = (dx * fwd[0] + dz * fwd[1]) / d, (dx * right[0] + dz * right[1]) / d
                k = 32767 / max(abs(lx), abs(ly))
                n = 40 if d > 500 else 16 if d > 150 else 6
                x.send('L=%d,%d,%d' % (lx * k, ly * k, n))
                time.sleep(n / 60.0)
        return True

    def __init__(self):
        self.P = Pair(sys.argv[2], sys.argv[3], sys.argv[4])
        self.P.h, self.P.g = Paced(self.P.h), Paced(self.P.g)
        self.h, self.g = self.P.h, self.P.g
        self.x = (self.h, self.g)
        self.t0 = time.time()

    def say(self, *a):
        print('%6.1f' % (time.time() - self.t0), *a, flush=True)

    def wait_play(self, secs=150):
        t = time.time()
        while time.time() - t < secs and not all(x.u32(CAM) == 4 for x in self.x):
            time.sleep(0.3)
        time.sleep(1.5)
        self.t0 = time.time()

    def settle(self, who, secs=40, near=60):
        """After a warp: wait until both PCs have this Bond in the same place (his copy glides at about 1400 units a second)."""
        t = time.time()
        while time.time() - t < secs:
            a, b = bpos(self.h, who), bpos(self.g, who)
            if d2(a, b) < near: return round(time.time() - t, 1)
            time.sleep(.1)
        return None

    def god(self, who, on=True):
        self.x[who].send('CVAR=ge_coop_test_god=%s' % ('true' if on else 'false'))

    def tags(self, n):
        for x in self.x:
            x.send('CVAR=ge_coop_test_list_tags=%d' % n)
        time.sleep(1.5)

    def flags(self):
        return self.h.u32(STAGE_FLAGS), self.g.u32(STAGE_FLAGS)

    def flagtext(self):
        return 'flags %08X/%08X' % self.flags()

    def wait_flag(self, flag, secs, both=False):
        t = time.time()
        while time.time() - t < secs:
            f = self.flags()
            if f[0] & flag and (not both or f[1] & flag):
                return round(time.time() - t, 1)
            time.sleep(0.2)
        return None

    def wait(self, fn, secs, step=0.2):
        t = time.time()
        while time.time() - t < secs:
            v = fn()
            if v:
                return round(time.time() - t, 1) or 0.01
            time.sleep(step)
        return None

    def texts(self, n=6):
        for f in ('COOPA', 'COOPB'):
            for l in self.P.log_lines(f, 'text', n):
                print('     %s %s' % (f, l))

    def shot(self, what):
        self.P.shot(what)

    def cap(self, what):
        for x in self.x:
            x.send('CAPTURE=%s_%s' % (self.P.name, what))

    def inv(self):
        for x in self.x:
            x.send('CVAR=ge_coop_test_inventory=true')
        time.sleep(1.2)
        for f in ('COOPA', 'COOPB'):
            for l in self.P.log_lines(f, 'carries', 2):
                print('     %s %s' % (f, l))

    def hand(self, who):
        return self.x[who].s32(player(self.x[who], who) + 2344)

    def chr(self, i, who=0):
        """(prop, chr, pos, act) of the chr with this id."""
        x = self.x[who]
        for c in chrs(x):
            if x.u32(c[1]) >> 16 == i:
                return c
        return None

    def chrtext(self, i):
        out = []
        for w in (0, 1):
            c = self.chr(i, w)
            out.append('gone' if not c else 'act %d dmg %.1f/%.1f at %s' % (
                c[3], self.x[w].f32(c[1] + 0xFC), self.x[w].f32(c[1] + 0x100), [round(v) for v in c[2]]))
        return 'chr %d host: %s | guest: %s' % (i, out[0], out[1])

    def alive(self, i):
        c = self.chr(i)
        return bool(c) and c[3] not in (4, 5)

    def face(self, who, pos, up=0.0, tol=1.5):
        x = self.x[who]
        me = bpos(x, who)
        turn_to(x, who, yaw_to(me[0], me[2], pos[0], pos[2]), tol=max(tol, 1.0))
        aim_up(x, who, pos, up)

    def fine_yaw(self, who, pos, tol=1.2):
        """Finer turn than turn_to: small stick pulses."""
        x = self.x[who]
        for _ in range(40):
            me = bpos(x, who)
            want = math.degrees(math.atan2(-(pos[0] - me[0]), pos[2] - me[2]))
            e = (want - yaw(x, who) + 540) % 360 - 180
            if abs(e) < tol:
                return e
            mag = 22000 if abs(e) > 30 else (12000 if abs(e) > 6 else 9500)
            x.send('R=%d,0,%d' % (mag if e > 0 else -mag, 3 if abs(e) > 30 else 1))
            time.sleep(0.12)
        return e

    CURVE = [(0.0, 7000), (0.02, 8000), (0.04, 9000), (0.07, 10000), (0.12, 11000), (0.17, 12000), (0.3, 14000),
             (0.48, 16000), (1.24, 22000), (3.5, 32767)]

    def stick(self, e):
        """Stick value (and polls) that turns the view by about e degrees (measured with pt.py)."""
        a, polls = abs(e), 1
        if a > 3.5:
            polls = min(int(a / 3.5), 12)
            a = 3.5
        for (d0, m0), (d1, m1) in zip(self.CURVE, self.CURVE[1:]):
            if a <= d1:
                m = m0 + (m1 - m0) * (a - d0) / (d1 - d0)
                break
        return int(m if e > 0 else -m), polls

    def err(self, who, pos):
        x = self.x[who]
        ex, ey, ez = eye(x, who)
        want = math.degrees(math.atan2(-(pos[0] - ex), pos[2] - ez))
        up = math.degrees(math.atan2(pos[1] - ey, math.hypot(pos[0] - ex, pos[2] - ez)))
        return (want - yaw(x, who) + 540) % 360 - 180, up - pitch(x, who)

    def aim(self, who, pos, tol=0.35, steps=40):
        """Both axes at once, closed loop on the measured stick curve. pos may be a function (moving target)."""
        x = self.x[who]
        for _ in range(steps):
            q = pos() if callable(pos) else pos
            if q is None:
                return None
            ey, ep = self.err(who, q)
            if abs(ey) < tol and abs(ep) < tol:
                return ey, ep
            sx, nx = self.stick(ey)
            sy, ny = self.stick(ep)
            if abs(ey) > 4 or abs(ep) > 4:  # the big turn first, one axis at a time
                if abs(ey) >= abs(ep):
                    x.send('R=%d,0,%d' % (sx, nx))
                else:
                    x.send('R=0,%d,%d' % (sy, ny))
                time.sleep(0.16 + max(nx, ny) / 60.0)
            else:
                x.send('R=%d,%d,1' % (sx if abs(ey) > 0.1 else 0, sy if abs(ep) > 0.1 else 0))
                time.sleep(0.17)
        return self.err(who, pos() if callable(pos) else pos)

    def gun(self, who, item=4):
        return hold(self.x[who], who, item, 'Y')

    def shoot_chr(self, who, i, shots=12, dy=55, fire=1, gap=0.35):
        """Real shots at chr i (aimed at its head by dy over its root) until it dies."""
        x = self.x[who]
        for n in range(shots):
            c = self.chr(i, who)
            if not c or c[3] in (4, 5) or not self.alive(i):
                return n
            p = (c[2][0], c[2][1] + dy, c[2][2])
            self.aim(who, p)
            x.send('FIRE=%d' % fire)
            time.sleep(gap)
        return None if self.alive(i) else shots

    def head(self, who, i, dy=58):
        c = self.chr(i, who)
        return (c[2][0], c[2][1] + dy, c[2][2]) if c and c[3] not in (4, 5) else None

    def snipe(self, who, i, pads=None, shots=10, dy=58, gap=0.35, fire=1):
        """Real shots at chr i: from pads if given (one pad until 4 shots missed), aiming again before each shot."""
        x = self.x[who]
        for n in range(shots):
            q = self.head(who, i, dy)
            if q is None or not self.alive(i):
                return n
            if pads and n % 4 == 0:
                warp(x, pads[(n // 4) % len(pads)], face=(q[0], q[2]))
            self.aim(who, lambda: self.head(who, i, dy))
            x.send('FIRE=%d' % fire)
            time.sleep(gap)
        return None if self.alive(i) else shots

    def shoot_obj(self, who, tag, pos, pads, tries=4, dy=0, fire=2):
        """Real shots at the tagged object from these pads; 'cmd' when only the test command did it."""
        x = self.x[who]
        obj = self.P.tag_obj(tag)
        if destroyed(x, obj):
            return 'already destroyed'
        for pad in pads:
            warp(x, pad, face=(pos[0], pos[2]))
            time.sleep(0.3)
            self.aim(who, (pos[0], pos[1] + dy, pos[2]))
            for _ in range(tries):
                x.send('FIRE=%d' % fire)
                time.sleep(1.0)
                if destroyed(x, obj):
                    return 'shot from pad %d' % pad
        time.sleep(1.5)
        if destroyed(x, obj):
            return 'shot'
        x.send('CVAR=ge_coop_test_obj_tag=%d' % tag)
        time.sleep(2)
        return 'TEST COMMAND (no clear shot)'

    def both_destroyed(self, tag):
        o = self.P.tag_obj(tag)
        return destroyed(self.h, o), destroyed(self.g, o)

    def objstates(self):
        self.P.report('status')

    def crashed(self):
        out = []
        for f in ('COOPA', 'COOPB'):
            out += self.P.log_lines(f, 'Game crashed', 2)
        return out

    def over(self):
        return self.h.u32(MATCH) >= 8 and self.g.u32(MATCH) >= 8

    def ending(self, name, secs=60, press=True):
        """Follow the end: cameras, stage, menus; pictures; then the debrief."""
        t = time.time()
        last = None
        k = 0
        while time.time() - t < secs:
            s = 'cam %d/%d match %d/%d stage %s/%s menu %s/%s %s' % (
                self.h.u32(CAM), self.g.u32(CAM), self.h.u32(MATCH), self.g.u32(MATCH), self.h.stage(), self.g.stage(),
                self.h.menu(), self.g.menu(), self.flagtext())
            if s != last:
                self.say('  end:', s)
                self.shot('%s%d' % (name, k))
                k += 1
                last = s
            if self.h.stage() == 90 and self.g.stage() == 90 and self.h.menu() in (13, 14) and self.g.menu() in (13, 14):
                time.sleep(2)
                self.cap(name + '_debrief')
                self.shot(name + '_debrief')
                return True
            time.sleep(0.7)
        return False
