# lib8.py: lane 8 helpers on top of l4 (lane 4) and l3lib (lane 3: paced presses).
# Scripts: python -I x.py <TOOLS> <M> <R> <tag> [phases]
import sys, time, math, threading, os
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l3lib
from l3lib import Paced
import l4
from l4 import *
from poke import Poker

P = Pair(sys.argv[2], sys.argv[3], sys.argv[4])
P.h, P.g = Paced(P.h), Paced(P.g)
l4.HOST[0] = P.h
h, g = P.h, P.g
X = (h, g)
NAME = ('host', 'guest')


def F(x=None):
    return (x or h).u32(STAGE_FLAGS)


def until(cond, secs, note, step=0.2):
    T = time.time()
    while time.time() - T < secs:
        if cond():
            say('OK', note, 'after %.1f s' % (time.time() - T), flags(P))
            return True
        time.sleep(step)
    say('TIMEOUT', note, 'after %d s' % secs, flags(P))
    return False


def go(who, pts, near=30, secs=20, done=None, quiet=True):
    """Run through the points (x, z), steering relative to the view (no turning)."""
    x, t = X[who], time.time()
    for px, pz in pts:
        while True:
            if time.time() - t > secs or (done and done()):
                return False
            me = bpos(x, who)
            dx, dz = px - me[0], pz - me[2]
            d = math.hypot(dx, dz)
            if d < near:
                break
            a = math.radians(yaw(x, who))
            fwd, right = (-math.sin(a), math.cos(a)), (-math.cos(a), -math.sin(a))
            ly, lx = (dx * fwd[0] + dz * fwd[1]) / d, (dx * right[0] + dz * right[1]) / d
            k = 32767 / max(abs(lx), abs(ly))
            n = 40 if d > 500 else 16 if d > 150 else 5 if d > 60 else 2
            x.send('L=%d,%d,%d' % (lx * k, ly * k, n))
            time.sleep(n / 60.0 + (0.12 if n < 6 else 0))
        if not quiet:
            say('     at', [round(v) for v in bpos(x, who)], 'for', (px, pz))
    return True


def god(on, who=(0, 1)):
    for w in who:
        X[w].send('CVAR=ge_coop_test_god=%s' % ('true' if on else 'false'))
    time.sleep(0.4)


def revive(who, secs=40):
    """START every 0.7 s until this Bond is up again."""
    x, t = X[who], time.time()
    while time.time() - t < secs:
        if x.u32(player(x, who) + 480) == 0:
            time.sleep(1.0)
            return round(time.time() - t, 1)
        x.game.send('START')
        time.sleep(0.7)
    return None


def die(who):
    god(False, (who,))
    X[who].send('HARM=2')
    ok = l4_wait(lambda: X[who].u32(player(X[who], who) + 480) != 0, 8)
    say(NAME[who], 'dead after', ok, '; on host/guest PC', h.u32(player(h, who) + 480), g.u32(player(g, who) + 480))
    time.sleep(3)
    r = revive(who)
    say(NAME[who], 'back after', r, 's; dead on host/guest PC', h.u32(player(h, who) + 480), g.u32(player(g, who) + 480),
        'health', round(health(h, who)[0], 2), round(health(g, who)[0], 2), 'at', [round(v) for v in bpos(X[who], who)])
    god(True, (who,))
    return r


def l4_wait(fn, secs, step=0.1):
    t = time.time()
    while time.time() - t < secs:
        if fn():
            return round(time.time() - t, 1) or 0.01
        time.sleep(step)
    return None


def pos_of(x, prop):
    return tuple(round(x.f32(prop + 12 + 4 * k)) for k in range(3))


def give_ammo(who, slot, n):
    x = X[who]
    Poker(x.game).w32(player(x, who) + 4580 + 4 * slot, n)


def chrlist(x):
    return [(chrnum(x, c), x.u8(c[1] + 15), c[3], [round(v) for v in c[2]], '%X' % ailist_of(x, c[1])[0]) for c in chrs(x)]


def coop_log(pattern, n=6):
    c = 0
    for f in ('COOPA', 'COOPB'):
        for l in P.log_lines(f, pattern, n):
            print('     %s %s' % (f, l), flush=True); c += 1
    return c


def up(note=''):
    """A Bond who lies dead (an explosion: the god test setting doesn't cover it) presses START until he is back. Returns who was down."""
    down = [w for w in (0, 1) if X[w].u32(player(X[w], w) + 480) != 0]
    for w in down:
        say(NAME[w], 'was down', note, '- START, back after', revive(w), 's', inv(X[w], w))
    return down


def lie_down(who, secs=15):
    """This Bond dies and is left lying there (no START)."""
    x = X[who]; god(False, (who,)); t = time.time()
    while time.time() - t < secs and x.u32(player(x, who) + 480) == 0:
        x.send('HARM=2'); time.sleep(0.6)
    say(NAME[who], 'lies dead and stays down: dead on host/guest PC', h.u32(player(h, who) + 480), g.u32(player(g, who) + 480))
