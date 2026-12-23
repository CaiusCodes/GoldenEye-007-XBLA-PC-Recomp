# statue.py <T> <M> <R> <tag> [phases]: Statue (stage 22) on 00 Agent in co-op, start to its real end. run_m.sh 22 statue.py <tag> <phases>
#  i start state   v guest listens to Valentin   t guest meets Trevelyan unarmed   h helicopter, countdown   n guest frees Natalya and takes her away before the blast
#  c recorder at the same place on both, taken by the guest   D guest dies with the recorder   H host dies   o Mishkin's group: guest listens
#  r room lists   e the guest walks out   E the host walks out   w closing scene watched on both (camera, bodies, doors)   K failure: the guest shoots Valentin
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
import q1lib as q1
import nav as navm
PH = sys.argv[5] if len(sys.argv) > 5 else 'ivthncDHorwe'
import l4
l4.AVOID = set(l4.AVOID) | {18, 19, 22, 223, 224, 225, 226, 227}   # the exit's room: a Bond put there ends the mission
wait_fp(P); settle(P)
tags = tagged(P, 20)
N = navm.Nav(h.game, verbose=False)
RAW = (h.game, g.game)


def who_(x, body): return [(chrnum(x, c), c[3], [round(v) for v in c[2]], 'hidden' if x.u32(c[1] + 0x14) & 0x400 else '') for c in chrs(x) if x.u8(c[1] + 15) == body]
def foot(who, goal, near=45, secs=60, stop=None):
    t = time.time(); ok = N.go(RAW[who], who, goal, near=near, secs=secs, stop=stop)
    say(NAME[who], 'on foot to', [round(v) for v in goal], ok, 'in %.0f s' % (time.time() - t), 'now', [round(v) for v in bpos(X[who], who)]); return ok
def reach(who, goal, near=60, r0=150, r1=1500, secs=25, stop=None):
    """Warp to a pad near the goal and walk the rest on the floor tiles."""
    for pad in near_pads(X[who], goal, r0, r1, dy=300, n=4):
        up(); warp(X[who], pad, face=(goal[0], goal[2])); together(P, 25)
        if foot(who, goal, near=near, secs=secs, stop=stop): return pad
    return None
def follow(secs, stop, note, say_every=10, extra=None):
    t0 = last = time.time()
    while time.time() - t0 < secs:
        if stop(): break
        if time.time() - last > say_every: last = time.time(); say('   ', note, flags(P), 'guest', [round(v) for v in bpos(g, 1)], extra() if extra else '')
        time.sleep(0.25)
    say('OK' if stop() else 'TIMEOUT', note, 'after %.0f s' % (time.time() - t0), flags(P)); return stop()
def both(bit): return lambda: F(h) & bit and F(g) & bit
def recorder(): return [pos_of(x, tags[1][4]) for x in X]
def in_world(prop): return [any(q[0] == prop for q in props(z)) for z in X]
def film(name, secs, gap=0.25):
    def run():
        t, k = time.time(), 0
        while time.time() - t < secs: P.shot('%s%02d' % (name, k)); k += 1; time.sleep(gap)
    T = threading.Thread(target=run, daemon=True); T.start(); return T
def talkpics(name, secs, every=5):
    return film(name, secs, every)


if 'i' in PH:
    say('Bonds', inv(h, 0), inv(g, 1), 'at', [round(v) for v in bpos(h, 0)], [round(v) for v in bpos(g, 1)], 'alive', alive_chrs(h), alive_chrs(g))
    for t in sorted(tags): print('  tag', t, 'type %d model %d pad %d prop %08X' % (tags[t][1], tags[t][2], tags[t][3], tags[t][4]), tags[t][5])
    P.report('start'); P.shot('start'); q1.compare(P, 'start'); say('Valentin (chr 1)', chr_text(h, num=1), '|', chr_text(g, num=1))

if 'K' in PH:   # the known failure: Valentin is shot, everything fails (flag 0x200000)
    v = chr_by_num(h, 1); X0, Y0, Z0 = v[2]; up(); hold(g, 1, 4, 'Y'); warp(g, 8, face=(X0 - 200, Z0)); together(P, 25); go(1, [(X0 + 90, Z0)], near=30, secs=6); say('guest holds', hand(g, 1)); F1 = film('val', 14, 1.0)
    for k in range(12):
        c = chr_by_num(g, 1)
        if not c or c[3] in (4, 5): break
        shoot_chr(P, 1, c, shots=3)
    say('Valentin', chr_text(h, num=1), '|', chr_text(g, num=1)); follow(20, both(0x200000), 'mission failed flag'); F1.join(16); P.report('Valentin shot')

if 'v' in PH:
    v = chr_by_num(h, 1); X0, Y0, Z0 = v[2]; say('Valentin', [round(q) for q in v[2]]); up()
    warp(g, 8, face=(X0 - 200, Z0)); together(P, 25); go(1, [(X0 + 90, Z0)], near=30, secs=6); snap(g, 1, X0, Y0 + 60, Z0, rounds=4)
    F1 = talkpics('val', 34); follow(60, both(0x100), 'Valentin has spoken (flag 0x100)'); F1.join(3); P.report('Valentin'); q1.compare(P, 'Valentin')

if 't' in PH:
    up(); hold(g, 1, 1, 'Y'); a = pad_pos(g, 59); say('guest unarmed: holds', hand(g, 1), 'host holds', hand(h, 0)); say('at pad', reach(1, a, near=120, r0=150, r1=3000)); follow(25, lambda: F(h) & 0x40000, 'Trevelyan is called')
    say('Trevelyan', who_(h, 8), who_(g, 8)); T = who_(h, 8)
    if T: snap(g, 1, T[0][2][0], bpos(g, 1)[1], T[0][2][2], rounds=3)
    F1 = talkpics('trev', 50); follow(80, both(0x8000), 'his talk is over (flag 0x8000)'); say('objective line', objective_line(P)); P.report('Trevelyan'); q1.compare(P, 'Trevelyan')

if 'h' in PH:
    follow(30, both(0x08000000), 'helicopter moved, countdown runs'); time.sleep(1.5); say('Natalya', who_(h, 16), who_(g, 16)); T2 = tagged(P, 20); say('helicopter', pos_of(h, T2[0][4]), pos_of(g, T2[0][4]), 'recorder', recorder())
    P.shot('heli'); P.report('helicopter')

if 'n' in PH:
    n = who_(h, 16); say('Natalya', n, who_(g, 16))
    if n:
        reach(1, tuple(n[0][2]), near=70, r0=250, r1=2500, stop=lambda: F(h) & 0x20000000); snap(g, 1, n[0][2][0], bpos(g, 1)[1] - 40, n[0][2][2], rounds=3); P.shot('nat0'); follow(25, both(0x20000000), 'Natalya freed (flag 0x20000000)'); P.shot('nat1')
        far = [p for p in near_pads(g, n[0][2], 1200, 3500, dy=400, n=6)]; warp(g, far[0], face=(n[0][2][0], n[0][2][2])); say('guest away at pad', far[0])
    follow(220, both(0x40000000), 'the blast (flag 0x40000000)', extra=lambda: 'Natalya %s' % who_(h, 16)); P.shot('blast'); time.sleep(4); P.report('after the blast')
    r = recorder(); say('RECORDER host', r[0], 'guest', r[1], 'SAME' if math.dist(*r) < 5 else 'DIFFERENT'); say('helicopter destroyed host/guest', destroyed(h, tags[0][0]), destroyed(g, tags[0][0])); say('Natalya', who_(h, 16), who_(g, 16)); q1.compare(P, 'blast')

if 'c' in PH:
    q = recorder()[1]; prop = 'p%08X' % tags[1][4]; F1 = None
    for pad in near_pads(g, q, 0, 2500, dy=300, n=5):
        up(); warp(g, pad, face=(q[0], q[2])); together(P, 25); F1 = film('rec', 8, 0.2); foot(1, q, near=20, secs=20, stop=lambda: prop in inv(g, 1)); time.sleep(0.6)
        if prop not in inv(g, 1): g.send('A'); time.sleep(0.8)
        if prop in inv(g, 1): break
    time.sleep(1); say('recorder with the guest', prop in inv(g, 1), 'lies in the world host/guest', in_world(tags[1][4])); F1 and F1.join(9); P.report('recorder')

if 'D' in PH:
    say('guest before', inv(g, 1)); die(1); say('guest after', inv(g, 1), 'KIA flag', h.u32(q1.KIA), g.u32(q1.KIA)); P.report('guest died with the recorder')
if 'H' in PH:
    say('host before', inv(h, 0)); die(0); say('host after', inv(h, 0)); P.report('host died')

if 'o' in PH:   # Mishkin (chr 10) and his men at the car park: listen from about 250, don't shoot
    up(); warp(h, 8); d9 = lambda: 'Bonds from pad 9: %s, Natalya %s' % ([round(math.dist(bpos(h, i), pad_pos(h, 9))) for i in (0, 1)], who_(h, 16))
    if 'S' not in PH: warp(g, 60)   # the group comes once the NEAREST living Bond is more than 5000 from pad 9 (S: the guest stays where he is)
    follow(40, lambda: F(h) & 0x02000000, 'Mishkin\'s group is there', extra=d9); say(d9()); time.sleep(3); hold(g, 1, 1, 'Y'); say('guest holds', hand(g, 1))
    say('group (body 19) host', who_(h, 19)); say('group guest', who_(g, 19)); o = [c for c in who_(h, 19) if c[0] == 10] or who_(h, 19)[:1]
    if o:
        F1 = talkpics('our', 45, 6); reach(1, tuple(o[0][2]), near=330, r0=500, r1=2500); snap(g, 1, o[0][2][0], o[0][2][1] + 50, o[0][2][2], rounds=3); follow(48, lambda: F(h) & 0x4000000, 'the talk (0x4000000 = the fight began)', extra=lambda: '')
        say('Natalya', who_(h, 16), who_(g, 16)); F1.join(8)
    P.report('Mishkin'); q1.compare(P, 'Mishkin')

if 'S' in PH and 'o' not in PH:   # both Bonds stay where they are: does Mishkin's group come?
    d9 = lambda: 'Bonds from pad 9: %s, Natalya %s' % ([round(math.dist(bpos(h, i), pad_pos(h, 9))) for i in (0, 1)], who_(h, 16))
    say(d9()); follow(45, lambda: F(h) & 0x02000000, 'Mishkin\'s group while a Bond is near the car park', extra=d9); say('group', who_(h, 19), who_(g, 19))

if 'T' in PH:   # the guest is far away, the host waits near the start
    d9 = lambda: 'Bonds from pad 9: %s' % [round(math.dist(bpos(h, i), pad_pos(h, 9))) for i in (0, 1)]
    up(); warp(g, 60); time.sleep(1); follow(30, lambda: F(h) & 0x02000000, 'Mishkin\'s group while only the host is near', extra=d9); say(d9())

if 'r' in PH: rooms(P, 'before the exit'); say('statuses', objective_line(P))

for who in ([1] if 'e' in PH else [0] if 'E' in PH else []):
    x = X[who]; up('before the exit'); warp(x, 20, face=(-19460, 5160)); together(P, 25); gd = tags[4][0]   # in front of the gate (doors tags 3 and 4)
    if 'w' in PH: W = scene_watch(P, 22); D = [door_watch(P, 22, tags[k][0]) for k in (3, 4)]
    snap(x, who, -19460, 1080, 5160, rounds=3); P.shot('gate'); x.send('A'); go(who, [(-19080, 5030)], near=40, secs=3); time.sleep(3.0); P.shot('gate1')   # back, out of the gate's swing
    say('gate after A by the', NAME[who], ['open %.2f/%.2f state %d/%d' % (h.f32(tags[k][0] + 0xB4), g.f32(tags[k][0] + 0xB4), h.u8(tags[k][0] + 0xBC), g.u8(tags[k][0] + 0xBC)) for k in (3, 4)])
    over = lambda: h.u32(CAM) != 4 or (h.u32(MATCH) or 0) >= 8
    go(who, [(-19080, 5030), (-19460, 5154), (-19840, 5278)], near=40, secs=5, done=over)   # straight through the middle, between the two leaves
    say(NAME[who], 'at', [round(v) for v in bpos(x, who)], flags(P)); say('END', ending(P, 60)); P.report('after')
    if 'w' in PH: W.join(5)
    say('KIA flag', h.u32(q1.KIA), g.u32(q1.KIA)); [z.send('A') for z in X]; time.sleep(2.5); P.shot('stats')
logs_check(P)
