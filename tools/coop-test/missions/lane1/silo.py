# Silo (stage 20) start to end: silo.py <tools> <M> <R> <tag> [attach] [steps...]   step=guest|host picks the player
# steps (default all): data boards fuel1 fuel2=host look2 die photo fuel3 fuel4 exit; run with SKIP=false, else no countdown   (plastique: rooms of pads 4, 12, 88, 95)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; R, tag = sys.argv[3], sys.argv[4]
steps = sys.argv[5:] or 'data boards fuel1 fuel2=host look2 die photo fuel3 fuel4 rooms exit'.split()
if 'attach' in steps:
    for x in (h, g): x.send('FARM')
    time.sleep(.6); g.send('CVAR=ge_coop_test_list_tags=100'); time.sleep(1.8)
else:
    boot(P); compare(P, 'start')
N = {h: Nav(h), g: Nav(g)}
W = lambda who: (g, 1, 'COOPB') if who == 'guest' else (h, 0, 'COOPA')
FUEL = {'fuel1': 4, 'fuel2': 12, 'fuel3': 88, 'fuel4': 95}
FUELWHO = {'fuel1': 'guest', 'fuel2': 'host', 'fuel3': 'guest', 'fuel4': 'guest'}


def objs():
    l = grep(P, 'COOPA', 'objectives: status', 1); return l[-1].split('status ')[1][:5] if l else '00000'


def timer(x):
    """the countdown on this PC, seconds left (0x82F34380, 60 a second; starts only after the intro's swirl: run with SKIP=false)"""
    v = x.f32(0x82F34380); return round(v / 60) if v is not None else None


def step_look():
    print('host', inv(P, 'COOPA')[0], '| guest', inv(P, 'COOPB')[1])
    for t in range(19):
        o = P.tag_obj(t)
        if o:
            p = h.u32(o + 16); print('tag', t, 'type', h.u8(o + 3), 'model', h.u32(o + 4) >> 16, [round(h.f32(p + 12 + 4 * k)) for k in range(3)] if p else None, 'flags %X' % h.u32(o + 8), end='; ')
    print()
    for q in props(h, 4): print('key', q[4], [round(c) for c in q[5]], 'opens %X' % h.u32(q[2] + 0x80), end='; ')
    print()
    for q in props(h, 1):
        l = h.u32(q[2] + 0x9C)
        if l: print('locked door', q[4], [round(c) for c in q[5]], 'lock %X' % l, end='; ')
    print()


def fuel(name, who=None):
    who = who or FUELWHO[name]; x, i, folder = W(who); k = FUEL[name]
    warp(x, k); time.sleep(.5); b = bondpos(x, i)
    n0 = [len([q for q in props(y, 8) if q[4]]) for y in (h, g)]
    print('   ', name, who, 'pad', k, 'at', [round(v) for v in b], 'before:', inv(P, folder)[i])
    bit = 1 << ('fuel1', 'fuel2', 'fuel3', 'fuel4').index(name)
    for t in range(3):       # until it lies in that fuel room
        hold(x, i, 34, 'B'); time.sleep(1.7); print('    holds', held(x, i))
        tilt(x, i, -25 - 15 * t); x.send('FIRE=1'); time.sleep(3)
        l = grep(P, 'COOPA', 'objectives: status', 1)
        if l and int(l[-1].split('photo flags')[1].split()[0], 16) & bit: break
        warp(x, k); time.sleep(.5)
    print('    after:', inv(P, folder)[i]); time.sleep(1)
    P.report('plastique in room %d by the %s' % (k, who)); P.shot(name)
    for nm, y in (('host', h), ('guest', g)):
        print('    near it on the', nm, [(q[3], q[4], [round(c) for c in q[5]]) for q in props(y) if d2(q[5], b) < 350 and q[3] in (8, 10, 34)])


for k in FUEL: globals()['step_' + k] = (lambda k: lambda who=None: fuel(k, who))(k)


def step_boards(who='guest'):
    for t, w in ((2, who), (3, who), (4, 'host'), (5, who)):
        x, i, folder = W(w); o = P.tag_obj(t); p = x.u32(o + 16)
        if not p: print('   board tag %d gone already' % t); continue
        pos = [x.f32(p + 12 + 4 * k) for k in range(3)]
        k = min((d2(pos, pad_pos(x, k)) + 3 * abs(pad_pos(x, k)[1] - pos[1]), k) for k in range(200) if any(pad_pos(x, k)) and k not in (72, 73, 86, 94))[1]
        warp(x, k); time.sleep(.4); N[x].go(x, i, (pos[0], pos[1] - 60, pos[2]), near=70, secs=15); x.send('FARM'); face(x, i, pos, tol=2)
        for _ in range(4):
            press(x, 'A', .8)
            if not x.u32(o + 16): break
        print('   board tag %d (%s) from pad %d, Bond at %s: prop host %X guest %X' % (t, w, k, [round(v) for v in bondpos(x, i)], h.u32(o + 16), g.u32(o + 16)))
    P.report('circuit boards'); print('   host', inv(P, 'COOPA')[0], '| guest', inv(P, 'COOPB')[1])


def step_data(who='guest'):
    """the scientist (chr 60) gives the tape up when a gun is pointed at him"""
    x, i, folder = W(who); q = chr_num(x, 60); print('   scientist', q and [round(v) for v in q[2]], q and q[3])
    hold(x, i, 5, 'Y'); k = min((d2(q[2], pad_pos(x, k)), k) for k in range(235) if any(pad_pos(x, k)) and 120 < d2(q[2], pad_pos(x, k)) < 700 and abs(pad_pos(x, k)[1] - q[2][1]) < 150)[1]
    warp(x, k); time.sleep(1.2)
    for n in range(14):
        q = chr_num(x, 60)
        if not q: break
        face(x, i, (q[2][0], q[2][1] + 20, q[2][2]), tol=2); time.sleep(.6)
        o = P.tag_obj(1); par = h.u32(o + 16)
        if q[3] == 16 and n > 3: break
    print('   act', q and q[3]); time.sleep(1.5)
    P.shot('data')
    o = P.tag_obj(1); p = x.u32(o + 16); pos = [x.f32(p + 12 + 4 * k) for k in range(3)] if p else None
    print('   tape at', pos and [round(v) for v in pos], 'scientist', [round(v) for v in q[2]] if q else None)
    if pos: N[x].go(x, i, (pos[0], pos[1] - 10, pos[2]), near=20, secs=15); x.send('FARM'); time.sleep(.5)
    P.report('telemetric data by the %s' % who); print('   ', inv(P, folder)[i])


def step_photo(who='guest'):
    x, i, _ = W(who); o = P.tag_obj(0); p = x.u32(o + 16); pos = [x.f32(p + 12 + 4 * k) for k in range(3)]
    hold(x, i, 40, 'B')
    for k in sorted(range(235), key=lambda k: abs(d2(pos, pad_pos(x, k)) - 330) + 3 * abs(pad_pos(x, k)[1] - pos[1]))[:5]:
        warp(x, k); time.sleep(.5); face(x, i, (pos[0], pos[1] + 60, pos[2]), tol=1.5); time.sleep(1.2); P.shot('photo%d' % k)
        x.send('FIRE=1'); time.sleep(2)
        if objs()[1] == '1': break
    P.report('satellite photographed by the %s from pad %d' % (who, k))


def step_die(who='guest'):
    die_and_respawn(P, 1 if who == 'guest' else 0, who)


def step_rooms():
    import subprocess; print(subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True).stdout.strip())


def step_exit(who='guest'):
    """into the lift by foot; no button once the closing scene has begun"""
    x, i, _ = W(who); compare(P, 'before the exit')
    q = pad_pos(x, 0xE8); warp(x, 199); time.sleep(.6); d0 = [x.f32(P.tag_obj(t) + 0xB4) for t in (13, 14)]
    face(x, i, (q[0], bondpos(x, i)[1], q[2]), tol=1); press(x, 'A', 1.6)
    print('   lift doors before %s, after A: host %s guest %s' % (d0, [round(h.f32(P.tag_obj(t) + 0xB4), 2) for t in (13, 14)], [round(g.f32(P.tag_obj(t) + 0xB4), 2) for t in (13, 14)])); P.shot('lift')
    for _ in range(12):
        if x.u32(CAM) == 7: break
        drive(x, 20, ly=32767); time.sleep(.4)
    x.send('FARM'); print('   at', [round(v) for v in bondpos(x, i)], 'camera mode', x.u32(CAM))
    finish(P, R, tag, press=0)


def step_look2():
    """each player looks at the other's thrown plastique"""
    for x, i, nm, k in ((h, 0, 'host', 4), (g, 1, 'guest', 12)):
        warp(x, k); time.sleep(.7); b = bondpos(x, i)
        for q in [q for q in props(x, 8) if d2(q[5], b) < 700 and x.u8(q[2] + 0x80) in (27, 34)][:1]:
            N[x].go(x, i, (q[5][0] + (b[0] - q[5][0]) * .3, b[1] - 150, q[5][2] + (b[2] - q[5][2]) * .3), near=30, secs=6); x.send('FARM'); face(x, i, q[5], tol=1); time.sleep(.3); P.shot('plq_' + nm)
            print('   the %s looks at item %d, model %d, %d away' % (nm, x.u8(q[2] + 0x80), q[4], d2(q[5], bondpos(x, i))))


for s in steps:
    if s == 'attach': continue
    f, _, who = s.partition('=')
    print('=== ' + s + ' (countdown host %s guest %s)' % (timer(h), timer(g))); globals()['step_' + f](*([who] if who else []))
    if not (h.alive() and g.alive()): print('A COPY IS GONE host %s guest %s' % (h.alive(), g.alive())); break
print('statistics'); stats(P)
