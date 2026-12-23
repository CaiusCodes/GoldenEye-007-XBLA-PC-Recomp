# Bunker 1 (stage 9) start to end: bunker1.py <tools> <M> <R> <tag> [steps...]
# steps (default all): pre cams key=guest photo doorkey boris data die exit
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
from follow import follow
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; R, tag = sys.argv[3], sys.argv[4]
steps = sys.argv[5:] or 'pre cams key=guest photo doorkey boris data die exit'.split()
if 'attach' in steps:
    for x in (h, g): x.send('FARM')
    time.sleep(.6); g.send('CVAR=ge_coop_test_list_tags=100'); time.sleep(1.8)
else:
    boot(P); compare(P, 'start')
N = {h: Nav(h), g: Nav(g)}
W = lambda who: (g, 1, 'COOPB') if who == 'guest' else (h, 0, 'COOPA')
NP = 105
PADS = [(k, pad_pos(h, k)) for k in range(NP)]


def shoot_tag(who, t, shots=3):
    """real shots at a tagged object from the nearest pads until it breaks"""
    x, i, _ = W(who); o = P.tag_obj(t); p = x.u32(o + 16)
    if held(x, i) != 5: hold(x, i, 5, 'Y'); time.sleep(1.2)
    if not p or destroyed(x, o): print('   tag %d already gone' % t); return True
    pos = [x.f32(p + 12 + 4 * k) for k in range(3)]
    c = sorted((math.hypot(q[0] - pos[0], q[2] - pos[2]), k) for k, q in PADS if q and any(q) and abs(q[1] - pos[1]) < 420)
    n = 0
    for d, k in [c for c in c if 150 < c[0] < 1600][:9]:
        warp(x, k); time.sleep(.4)
        face(x, i, (pos[0], pos[1] + 5, pos[2]), tol=.7)
        for _ in range(shots):
            x.send('FIRE=1'); n += 1; time.sleep(.7)
            if destroyed(x, o):
                time.sleep(1)
                print('   tag %d broken by the %s from pad %d (%d away), %d shots; destroyed host %s guest %s' % (t, who, k, d, n, destroyed(h, o), destroyed(g, o))); return True
    print('   tag %d not hit' % t); return False


def gadget(x, i, w, wait=2.5):
    r = hold(x, i, w, 'B'); time.sleep(1.6); x.send('FIRE=1'); time.sleep(wait); return r


def objs():
    l = grep(P, 'COOPA', 'objectives: status', 1); return l[-1].split('status ')[1][:5] if l else '00000'


def step_cams():
    warp(g, 89); time.sleep(.4); N[g].go(g, 1, (-1900, 200, 2072), near=50, secs=9); g.send('FARM'); hold(g, 1, 5, 'Y'); time.sleep(1.4)
    for _ in range(8):
        if destroyed(g, P.tag_obj(0)): break
        face(g, 1, (-2100, 441, 2072), tol=.7); g.send('FIRE=1'); time.sleep(.7)
    print('   tag 0 destroyed host %s guest %s' % (destroyed(h, P.tag_obj(0)), destroyed(g, P.tag_obj(0))))
    for t in (1, 2): shoot_tag('guest', t)
    shoot_tag('host', 3); P.report('cameras: 3 by the guest, 1 by the host')


def step_key(who='host'):
    x, i, folder = W(who); o = P.tag_obj(4)
    warp(x, 0x49); time.sleep(.4)
    q = chr_num(x, 14)
    if q: kill(x, i, q, secs=8)
    for t in range(5):
        N[x].go(x, i, (1190 + 20 * (t % 3), 120, 830 - 8 * t), near=30, secs=12); x.send('FARM')
        if 'w61' in inv(P, folder)[i]: break
    print('   ', inv(P, folder)[i])
    for _ in range(3):
        gadget(x, i, 46)
        if x.u32(player(x, i) + 4376): break
    face(x, i, (900, 100, 900), tol=2); print('    analysed', x.u32(player(x, i) + 4376))
    for _ in range(3):
        print('    throw', gadget(x, i, 61))
        if 'w61' not in inv(P, folder)[i]: break
    print('   ', inv(P, folder)[i]); P.report('GoldenEye key copied by the %s, original thrown away' % who)


def boris(): return find_body(h, 6)


def step_clear(who='guest', nums=(14, 12, 13, 18, 17, 0, 11, 15, 16, 4, 2)):
    """kill the guards near Boris first, with real shots"""
    x, i, _ = W(who); hold(x, i, 5, 'Y')
    for num in nums:
        q = chr_num(x, num)
        if not q or q[3] in (4, 5): continue
        c = sorted((abs(d2(q[2], p) - 430), k) for k, p in PADS if p and any(p) and abs(p[1] - q[2][1]) < 160)
        for _, k in c[:3]:
            warp(x, k); time.sleep(.35)
            if kill(x, i, chr_num(x, num) or q, secs=5): break
    b = boris(); print('   Boris', b and [round(v) for v in b[2]], b and b[3], objs())
    if objs() != '00000' or not b or b[3] == 15 or any(destroyed(h, P.tag_obj(t)) for t in (6, 7)): print('BAD START'); sys.exit(3)


def step_hits(who='guest', nums=(14, 18, 12, 17, 13, 0, 11, 15, 16, 4, 2)):
    '''clear the guards round Boris with the test hits (as real hits, no aiming) so that crossfire doesn't kill him'''
    x, i, _ = W(who); P.h.send('CVAR=ge_coop_test_god=true')
    for num in nums:
        q = chr_num(x, num)
        if not q or q[3] in (4, 5): continue
        k = min((d2(q[2], p) + 3 * abs(p[1] - q[2][1]), k) for k, p in PADS if p and any(p))[1]
        warp(x, k); time.sleep(.25)
        b = bondpos(x, i); near = min(chrs(x), key=lambda c: d2(c[2], b) if c[3] not in (4, 5) else 1e9)
        if x.u32(near[1]) >> 16 == 25: print('   Boris is nearest, guard %d left' % num); continue
        x.send('CVAR=ge_coop_test_hit=3'); time.sleep(3.2)
    b = boris(); print('   cleared; left', sorted(h.u32(c[1]) >> 16 for c in chrs(h) if c[3] not in (4, 5)), 'Boris', b and [round(v) for v in b[2]], b and b[3], objs())


class Clearer:
    """The other Bond kills guards with the test hits (real damage, no aiming) while something else goes on"""
    def __init__(self, who, nums): self.x, self.i, _ = W(who); self.nums = list(nums); self.next = 0; self.stage = 0
    def tick(self):
        if time.time() < self.next: return
        x, i = self.x, self.i
        if self.stage:
            bp = bondpos(x, i); l = [c for c in chrs(x) if c[3] not in (4, 5)]; near = min(l, key=lambda c: d2(c[2], bp), default=None)
            bo = [c for c in l if x.u32(c[1]) >> 16 == 25]
            if near and x.u32(near[1]) >> 16 != 25 and (not bo or d2(bo[0][2], bp) > d2(near[2], bp) + 250): x.send('CVAR=ge_coop_test_hit=1')   # one at a time, never Boris
            self.next = time.time() + 1.1; self.stage = (self.stage + 1) % 5; return
        while self.nums:
            q = chr_num(x, self.nums.pop(0))
            if q and q[3] not in (4, 5):
                warp(x, min((d2(q[2], p) + 3 * abs(p[1] - q[2][1]), k) for k, p in PADS if p and any(p))[1]); self.stage = 1; self.next = time.time() + .3; return


def near_con(x):
    """the pad near Boris's console"""
    c = sorted((abs(d2(p, (-1459, 0, 682)) - 170), k) for k, p in PADS if p and any(p) and 100 < p[1] < 230 and d2(p, (-1459, 0, 682)) > 60)
    print('   pads by the console', [(k, [round(v) for v in pad_pos(x, k)]) for _, k in c[:4]]); return c[0][1]


def step_boris(who='guest'):
    """keep the gun on Boris; the Bond keeps up with him by the test warp beside him (shortcut) instead of running"""
    x, i, _ = W(who); hold(x, i, 5, 'Y'); CON = (-1459, 0, 682)
    cl = Clearer('host' if who == 'guest' else 'guest', (14, 18, 12, 17, 13, 16, 11, 15))
    warp(x, 0x48); time.sleep(.3); c = find_body(x, 6); face(x, i, (c[2][0], c[2][1] + 10, c[2][2]), tol=2)
    if c[3] not in (15, 16): face(x, i, (c[2][0] + 90, c[2][1] + 90, c[2][2]), tol=2); x.send('FIRE=1'); time.sleep(.8)      # a shot past him: he notices
    N[x].go(x, i, (c[2][0], c[2][1] - 60, c[2][2]), near=95, secs=6); x.send('FARM')
    t0 = said = time.time(); there = 0; ahead = None
    while time.time() - t0 < 150 and objs()[2] == '0':
        c = find_body(x, 6)
        if not c: print('   Boris is gone'); break
        d = d2(c[2], bondpos(x, i)); con = d2(c[2], CON)
        if con > 1100: cl.tick()
        if con < 90 and c[3] in (1, 16): there = there or time.time()
        if there and grep(P, 'COOPA', 'prints text 7812', 1):
            # he works at the console by himself now; both Bonds leave, so no guard shoots at them past the computers
            if there > 0: warp(g, 0x48); warp(h, 0x49); there = -1; print('   he works; both Bonds leave the room')
            time.sleep(1)
        else:
            q = c[2]
            if d > 200 or d < 35: x.send('CVAR=ge_coop_test_warp_chr=6'); time.sleep(.25); c = find_body(x, 6) or c
            face(x, i, (c[2][0], c[2][1] + 10, c[2][2]), tol=3)
        if time.time() - said > 3:
            said = time.time(); print('   %3.0f s Boris at %s act %s, %d away, status %s flags %s' % (said - t0, [round(v) for v in c[2]], c[3], d2(c[2], bondpos(x, i)), objs(), flags(P)))
    P.report('Boris at the console (%s aiming)' % who); P.shot('boris')


def step_data(who='guest'):
    """the data thief on a mainframe; the other Bond takes over after two tries"""
    for t in (6, 7): print('   mainframe %d destroyed host %s guest %s' % (t, destroyed(h, P.tag_obj(t)), destroyed(g, P.tag_obj(t))))
    o = P.tag_obj(7)
    for w in (who, who, 'host' if who == 'guest' else 'guest'):
        x, i, _ = W(w); warp(x, 83); time.sleep(.4); hold(x, i, 55, 'B'); time.sleep(1.7)
        N[x].go(x, i, (-1213, 165, 719), near=14, secs=6); x.send('FARM'); face(x, i, (-1355, 240, 664), tol=1)
        x.send('FIRE=1'); sx, s2 = set(), set()
        for _ in range(30): time.sleep(.05); sx.add(x.u8(o + 2)); s2.add(h.u8(o + 2))
        time.sleep(5)
        print('   data thief by the %s from %s, holds %s: object state here %s, host %s, status %s' % (w, [round(v) for v in bondpos(x, i)], held(x, i), ['%02X' % v for v in sx], ['%02X' % v for v in s2], objs()))
        if objs()[3] != '0': break
    P.report('data')


def step_photo(who='guest'):
    x, i, _ = W(who); hold(x, i, 40, 'B')
    for k in (0x1B, 0x26, 0x46, 0x1C):
        warp(x, k); time.sleep(.5); face(x, i, (-477, 328, 449), tol=1.5); time.sleep(1.2); P.shot('photo%X' % k)
        x.send('FIRE=1'); time.sleep(2)
        if objs()[4] == '1': break
    P.report('main screen photographed by the %s' % who)


MF = ((-1461, 245, 573), (-1355, 245, 664))   # the mainframes: keep them out of the guards' line of fire


def hit_pad(q):
    """the nearest pad to a guard from which he doesn't shoot towards the mainframes"""
    def cost(p):
        c = d2(q, p) + 3 * abs(p[1] - (q[1] - 100))
        for m in MF:
            if d2(q, m) < 900 and (p[0] - q[0]) * (m[0] - q[0]) + (p[2] - q[2]) * (m[2] - q[2]) > 0: c += 1500
        return c
    return min((cost(p), k) for k, p in PADS if p and any(p))[1]


def hit_guard(x, i, num, secs=14):
    """warp to a pad near a guard and hit him with the test hits until he dies"""
    t0 = time.time()
    while time.time() - t0 < secs:
        q = chr_num(x, num)
        if not q or q[3] in (4, 5): return True
        warp(x, hit_pad(q[2])); time.sleep(.2); bp = bondpos(x, i)
        near = min([c for c in chrs(x) if c[3] not in (4, 5)], key=lambda c: d2(c[2], bp), default=None)
        if not near or x.u32(near[1]) >> 16 != num: time.sleep(.3); continue
        x.send('CVAR=ge_coop_test_hit=3'); time.sleep(2.6)
    return False


def step_pre(who='guest'):
    '''the guards of the computer room first, far from Boris'''
    x, i, _ = W(who)
    for num in (4, 2, 5, 3, 24, 23): print('   guard %d down: %s' % (num, hit_guard(x, i, num)), [destroyed(h, P.tag_obj(t)) for t in (6, 7)])
    # everyone else but the two with the keys, by both Bonds at once
    t0 = time.time(); busy = {}
    while time.time() - t0 < 130:
        live = [c for c in chrs(h) if c[3] not in (4, 5) and h.u32(c[1]) >> 16 in (1, 6, 7, 9, 10)]
        if not live: break
        for who2, (x2, i2) in (('guest', (g, 1)), ('host', (h, 0))):
            if time.time() < busy.get(who2, 0): continue
            c = [c for c in live if h.u32(c[1]) >> 16 not in [busy.get((w, 'n')) for w in ('guest', 'host') if w != who2]]
            if not c: continue
            num = h.u32(c[0][1]) >> 16; busy[(who2, 'n')] = num; warp(x2, hit_pad(c[0][2])); time.sleep(.2); bp = bondpos(x2, i2)
            near = min([q for q in chrs(x2) if q[3] not in (4, 5)], key=lambda q: d2(q[2], bp), default=None)
            nb = d2(c[0][2], (1092, 0, 731)) < 900   # one hit at a time near Boris
            if near and x2.u32(near[1]) >> 16 != 25: x2.send('CVAR=ge_coop_test_hit=%d' % (1 if nb else 3))
            busy[who2] = time.time() + (1.1 if nb else 2.7)
        time.sleep(.2)
    print('   %.0f s, guards left %s' % (time.time() - t0, [h.u32(c[1]) >> 16 for c in chrs(h) if c[3] not in (4, 5)]))
    b = boris(); print('   Boris', b and [round(v) for v in b[2]], b and b[3], objs())
    if objs() != '00000' or not b or b[3] == 15 or any(destroyed(h, P.tag_obj(t)) for t in (6, 7)): print('BAD START'); sys.exit(3)


def step_doorkey(who='guest'):
    x, i, folder = W(who); hold(x, i, 5, 'Y')
    for num, bit in ((0, 1), (8, 2)):
        print('   guard %d down: %s' % (num, hit_guard(x, i, num))); time.sleep(1.5)
        for _ in range(3):
            ks = [k for k in props(x, 4) if d2(k[5], bondpos(x, i)) < 1200]
            if not ks: break
            for k in ks: N[x].go(x, i, (k[5][0], k[5][1] - 10, k[5][2]), near=22, secs=12); x.send('FARM'); time.sleep(.3)
        print('   ', inv(P, folder)[i])


def step_die(): die_and_respawn(P, 1, 'guest')


def step_exit(who='guest'):
    x, i, folder = W(who)
    compare(P, 'before the exit'); warp(x, 0x6B if False else 0x45); time.sleep(.5)
    drv = [q for q in props(x, 1) if q[4] == 139]
    N[x].go(x, i, (4, 5, -1194), near=60, secs=30); x.send('FARM')
    print('   at', [round(v) for v in bondpos(x, i)]); 
    for q in drv: print('   exit door host/guest:', door_line(h, q), '|', door_line(g, q))
    N[x].go(x, i, (0, 330, -2500), near=30, secs=40)
    finish(P, R, tag, press=60)


for s in steps:
    if s == 'attach': continue
    f, _, who = s.partition('=')
    print('=== ' + s); globals()['step_' + f](*([who] if who else [])); 
    if not (h.alive() and g.alive()): print('A COPY IS GONE host %s guest %s' % (h.alive(), g.alive())); break
print('statistics'); stats(P)
