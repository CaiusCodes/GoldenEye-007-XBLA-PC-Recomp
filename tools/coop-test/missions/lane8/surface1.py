# surface1.py <T> <M> <R> <tag> [phases]: Surface 1 (stage 36) on 00 Agent in co-op, start to its real end. run_m.sh 36 surface1.py <tag> <phases>
#  i start state   d dish console (tag 1) by the guest   k safe key by the guest   D guest dies with the key   o officer (hut key) shot by the guest
#  H host dies   s hut door, safe, plans by the guest   v the vent's four padlocks shot by the guest   r room lists
#  e the host drops into the vent (leaves last)   E the guest does   x failure: the guest shoots the dish console to pieces
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
import q1lib as q1
import nav as navm
PH = sys.argv[5] if len(sys.argv) > 5 else 'idkDoHsvre'
KEY = (-10577, 191, -19225); DISH = (2621, 730, -11167); SAFE = (5348, 105, -18796); PLANS = (5349, 106, -18831); VENT = (6830, 299, -5441)
wait_fp(P); settle(P)
tags = tagged(P, 8)
N = navm.Nav(h.game)
RAW = (h.game, g.game)


def foot(who, goal, near=45, secs=60, stop=None):
    """On foot over the floor tiles."""
    t = time.time(); ok = N.go(RAW[who], who, goal, near=near, secs=secs, stop=stop)
    say(NAME[who], 'on foot to', [round(v) for v in goal], ok, 'in %.0f s' % (time.time() - t), 'now', [round(v) for v in bpos(X[who], who)])
    return ok


def film(name, secs, gap=0.25):
    """Pictures of both screens all the time for `secs` seconds (thread)."""
    def run():
        t, k = time.time(), 0
        while time.time() - t < secs:
            P.shot('%s%02d' % (name, k)); k += 1; time.sleep(gap)
    T = threading.Thread(target=run, daemon=True); T.start(); return T


def near_obj(x, pos, r, typ):
    return [q[1:] for q in q1.near(x, pos, r, typ)]


def doorline(q): return ' / '.join('%s open %.2f state %d lock %X' % (n, x.f32(q[2] + 0xB4), x.u8(q[2] + 0xBC), x.u32(q[2] + 0x9C)) for n, x in (('host', h), ('guest', g)))


def gun(who, w=5):
    """Holds the silenced PP7 (5) or another pistol; spare 9 mm rounds put back when short."""
    x = X[who]
    if hand(x, who) != w: hold(x, who, w, 'Y')
    if hand(x, who) != w: hold(x, who, 4, 'Y')
    if ammo(x, who)[1] < 40: give_ammo(who, 1, 150); say('SHORTCUT: 150 9 mm rounds into the', NAME[who], 'pocket')
    say(NAME[who], 'holds', hand(x, who), 'ammo', ammo(x, who)[:4])


WATCH = {'on': True}
def text_watch(x, name):
    """Thread: every new text in the four message lines (100 characters per player at 0x82F1F480) and the players' ticks left (player+4740) on one PC."""
    last, run = None, None
    while WATCH['on']:
        try:
            b = x.read(0x82F1F480, 808); t = [b[202 * i:202 * i + 200].decode('utf-16-be', 'replace').split('\0')[0].strip() for i in range(4)]; n = [x.s32(player(x, i) + 4740) for i in (0, 1)]; r = [v >= 0 for v in n]
        except Exception: continue
        if t != last or r != run: say('   TEXT %s PC lines %s ticks %s (current player %d)' % (name, t[:2] + [v for v in t[2:] if v], n, x.u32(0x82F1FC70)))
        last, run = t, r
        time.sleep(0.004)
for _x, _n in ((h, 'host'), (g, 'guest')): threading.Thread(target=text_watch, args=(_x, _n), daemon=True).start()
def grate(o): return ' | '.join('%s flags %08X/%08X run %08X open %.1f speed %.2f state %d' % (n, x.u32(o + 8), x.u32(o + 12), x.u32(o + 100), x.f32(o + 0xB4), x.f32(o + 0xB8), x.u8(o + 0xBC)) for n, x in (('host', h), ('guest', g)))
def grate_watch(secs):
    """Thread: every change of the vent's grate (tag 5, a door that falls away) on both PCs."""
    def run():
        o, t0, last = tags[5][0], time.time(), None
        while time.time() - t0 < secs:
            try: v = grate(o)
            except Exception: return
            if v != last: say('   GRATE', v, 'cam', h.u32(CAM), g.u32(CAM)); last = v
            time.sleep(0.05)
    T = threading.Thread(target=run, daemon=True); T.start(); return T


if 'i' in PH:
    say('Bonds', inv(h, 0), inv(g, 1), 'at', [round(v) for v in bpos(h, 0)], [round(v) for v in bpos(g, 1)], 'alive', alive_chrs(h), alive_chrs(g))
    for t in sorted(tags): print('  tag', t, 'type %d model %d pad %d prop %08X' % (tags[t][1], tags[t][2], tags[t][3], tags[t][4]), tags[t][5], 'state %02X/%02X' % (h.u8(tags[t][0] + 2), g.u8(tags[t][0] + 2)))
    P.report('start'); P.shot('start'); q1.compare(P, 'start'); rooms(P, 'start')

if 'd' in PH or 'x' in PH:
    up('before the dish'); warp(g, 283, face=(DISH[0], DISH[2])); together(P, 25); foot(1, (2527, 675, -11169), near=25, secs=25); snap(g, 1, *DISH, rounds=4)
    P.shot('dish0')
    if 'x' in PH:
        gun(1); m = tags[1]; q = m[5]; say('console', q, 'destroyed h/g', destroyed(h, m[0]), destroyed(g, m[0]))
        F1 = film('boom', 6, 0.5)
        for k in range(10):
            if destroyed(h, m[0]): break
            snap(g, 1, *q, rounds=2); g.send('FIRE=3'); time.sleep(1.0)
        say('console shot by the guest: destroyed host/guest', destroyed(h, m[0]), destroyed(g, m[0]), 'damage %.0f/%.0f' % (h.f32(m[0] + 112), g.f32(m[0] + 112)))
        until(lambda: F(h) & 0x800 and F(g) & 0x800, 12, 'dish failed (flag 0x800 on both)'); F1.join(8); P.report('dish shot')
    else:
        F1 = film('dish', 4, 0.4); g.send('A'); until(lambda: F(h) & 0x100 and F(g) & 0x100, 8, 'dish off (flag 0x100 on both)'); F1.join(6)
        say('dish motor (tag 6) flags2 host/guest %08X/%08X' % (h.u32(tags[6][0] + 12), g.u32(tags[6][0] + 12)) if 6 in tags else 'no tag 6'); P.report('dish by the guest'); q1.compare(P, 'dish')

if 'k' in PH:
    up('before the key'); warp(g, 0); together(P, 25); K = near_obj(g, KEY, 60, 4); prop = 'p%08X' % K[0][0] if K else None; say('safe key', prop, 'on host/guest', len(near_obj(h, KEY, 60, 4)), len(K))
    F1 = film('key', 16, 0.2); foot(1, KEY, near=20, secs=12, stop=lambda: prop in inv(g, 1)); time.sleep(1.5)
    say('guest', inv(g, 1), 'key left host/guest', len(near_obj(h, KEY, 60, 4)), len(near_obj(g, KEY, 60, 4))); F1.join(18); P.report('safe key')

if 'D' in PH:
    say('guest before', inv(g, 1)); die(1); say('guest after', inv(g, 1), 'KIA flag', h.u32(q1.KIA), g.u32(q1.KIA)); P.report('guest died with the key')

if 'o' in PH:
    up('before the officer')
    for k in range(4):
        c = find_body(h, 18)
        if not c or c[3] in (4, 5): break
        say('officer (body 18)', chr_text(h, body=18), '| guest', chr_text(g, body=18)); pads = near_pads(g, c[2], 120, 900, dy=300, n=6)
        say('pads', pads); warp(g, pads[k % len(pads)], face=(c[2][0], c[2][2])); together(P); gun(1)
        for v in range(8):
            c = find_body(g, 18)
            if not c or c[3] in (4, 5): break
            if not shoot_chr(P, 1, c, shots=3): snap(g, 1, *c[2], rounds=2)
    time.sleep(2.5); c = find_body(g, 18); say('officer dead host/guest', chr_text(h, body=18), '|', chr_text(g, body=18), 'guest', inv(g, 1))
    for z, n in ((h, 'host'), (g, 'guest')): print('   keys lying on the', n, 'PC', [(('%08X' % q[0]), q[1], [round(v) for v in q[5]]) for q in q1.props(z, 4)])
    P.shot('officer'); P.report('officer')

if 'o' in PH or 'O' in PH:   # the hut key he dropped
    up('before the hut key'); K = [q for q in q1.props(g, 4) if q[1] == 1 and q[0] != (tags[0][4] if 0 in tags else 0)]
    if K:
        for x, n, i in ((h, 'host', 0), (g, 'guest', 1)):
            e = x.u32(player(x, i) + 4764); print('   %s: key prop %08X object %08X; names:' % (n, K[0][0], x.u32(K[0][0] + 8)))
            while e: print('      object %08X texts %s' % (x.u32(e + 36), ' '.join('%04X' % x.u32(e + 12 + 4 * j) for j in range(5)))); e = x.u32(e + 32)
        q = K[0][5]; prop = 'p%08X' % K[0][0]; pads = near_pads(g, q, 100, 1200, dy=300, n=3); warp(g, pads[0], face=(q[0], q[2])); together(P, 25); F1 = film('hutkey', 9, 0.2); foot(1, q, near=15, secs=15, stop=lambda: prop in inv(g, 1)); time.sleep(0.8)
        say('hut key', prop, 'with the guest', prop in inv(g, 1), 'in the world host/guest', *[any(r[0] == K[0][0] for r in props(z)) for z in X]); F1.join(10); P.report('hut key')

if 'H' in PH:
    say('host before', inv(h, 0)); die(0); say('host after', inv(h, 0)); P.report('host died')

if 's' in PH:
    up('before the hut'); warp(g, 260); together(P, 25); foot(1, (5600, 68, -18190), near=30, secs=30); hut = near_obj(g, (5499, 150, -18162), 80, 1)
    if hut:
        hut = hut[0]; say('hut door', doorline(hut)); snap(g, 1, 5499, 175, -18162, rounds=4); F1 = film('hut', 3); g.send('A'); time.sleep(2.5); say('hut door after A by the guest', doorline(hut)); F1.join(5)
    foot(1, (5349, 68, -18690), near=30, secs=45); sd = [q for q in q1.props(h, 1) if q[4] == 293]
    if sd:
        sd = sd[0]; say('safe door', doorline(sd)); snap(g, 1, SAFE[0], SAFE[1] + 15, SAFE[2], rounds=4); P.shot('safe'); g.send('A'); time.sleep(3); say('safe door after A by the guest', doorline(sd)); P.shot('safeopen')
    F1 = film('plans', 6, 0.15); pp = 'p%08X' % tags[2][4] if 2 in tags else None
    for near in (60, 40, 25):
        go(1, [(PLANS[0], PLANS[2])], near=near, secs=2, done=lambda: pp in inv(g, 1)); time.sleep(0.6)
        if pp in inv(g, 1): break
        snap(g, 1, *PLANS, rounds=2); g.send('A'); time.sleep(0.6)
    say('plans in the guest\'s pocket', pp in inv(g, 1), inv(g, 1), 'in the world host/guest', *[any(q[0] == tags[2][4] for q in props(z)) for z in X]); F1.join(8); P.report('plans'); q1.compare(P, 'plans')

if 'v' in PH:
    up('before the vent'); warp(g, 47); together(P, 25); gun(1); grate_watch(45)
    locks = [q for q in q1.props(g, 3) if q[4] == 63 and math.hypot(q[5][0] - 6825, q[5][2] + 5441) < 400]
    for q in sorted(locks, key=lambda q: math.hypot(q[5][0] - 6826, q[5][2] + 5241)):
        n = 0
        while not destroyed(h, q[2]) and n < 10:
            snap(g, 1, q[5][0], q[5][1] + 2, q[5][2], rounds=4); g.send('FIRE=1'); n += 1; time.sleep(0.7)
        say('padlock %s: %d shots by the guest, destroyed host/guest' % ([round(v) for v in q[5]], n), destroyed(h, q[2]), destroyed(g, q[2]))
    P.shot('locks'); P.report('locks'); q1.compare(P, 'locks')
    if 'a' in PH:   # the guest steps back from the grate: does it fall away?
        up(); warp(g, 48 if False else 260); time.sleep(3); P.shot('away'); warp(g, 47); time.sleep(1.0); snap(g, 1, *VENT, rounds=3); P.shot('back')

if 'r' in PH: rooms(P, 'before the exit'); say('statuses', objective_line(P))

for who in ([1] if 'E' in PH else [0] if 'e' in PH else []):
    x = X[who]; up('before the exit'); warp(x, 47); together(P, 25); vd = tags.get(5); W = scene_watch(P, 36); grate_watch(40)
    if vd: say('vent door', doorline((0, 0, vd[0])))
    snap(x, who, *VENT, rounds=4); P.shot('vent'); x.send('A'); time.sleep(0.3)
    if vd: say('vent door after A by the', NAME[who], doorline((0, 0, vd[0])))
    go(who, [(VENT[0], VENT[2])], near=15, secs=8, done=lambda: F(h) & 0x8000 or h.u32(CAM) != 4)
    say(NAME[who], 'at', [round(v) for v in bpos(x, who)], flags(P)); say('END', ending(P, 60, shots=(0.5, 1.5, 3, 4.5, 6, 7.5, 9, 10.5, 12))); W.join(5); P.report('after')
    say('KIA flag', h.u32(q1.KIA), g.u32(q1.KIA))
WATCH['on'] = False; logs_check(P)
