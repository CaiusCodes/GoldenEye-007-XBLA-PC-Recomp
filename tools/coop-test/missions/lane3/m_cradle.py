# m_cradle.py: Cradle on 00 Agent, end to end. bash play.sh 41 2 <tag> m_cradle.py [die=guest|host|both] [end=host|guest] [down=guest|host] [fail=time] [fall=guest|host]
# The clock starts when Trevelyan is at his first place; the guest shoots the console; both Bonds shoot Trevelyan in turn until he goes down the
# shaft; the end= Bond goes to the lowest platform, kills him there and so ends the mission (the other one stays up). die=: killed once each after the console.
# down=: that Bond is killed just before Trevelyan's end and stays down. fail=time: the console is left alone. fall=: that Bond is dropped under the antenna first.
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
import subprocess, math
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.tags(48)
def arg(k, d): return ([a[len(k) + 1:] for a in sys.argv if a.startswith(k + '=')] or [d])[0]
def who(v): return {'guest': 1, 'host': 0}[v]
DIE, DOWN, FAIL, FALL, END = arg('die', ''), arg('down', ''), arg('fail', ''), arg('fall', ''), who(arg('end', 'host'))
OTHER = 1 - END
LISTS = {0x82CF3E20: 'TH leaves for the shaft', 0x82CF3D90: '0415 climbs down', 0x82CF3DA4: '0417 waits below', 0x82CF3DD0: '0416 mocks', 0x82CF4570: '0418 last stand',
         0x82CF3B90: 'stands', 0x82CF3CC0: 'runs', 0x82CF3A98: 'start'}
NAMES = {0x100: 'TREVELYAN GONE', 0x200: 'console destroyed', 0x400: 'Trevelyan arrived', 0x800: 'TIME OUT', 0x10000000: 'fell to the end', 0x20000000: 'scene done'}
def clock(): return ['run %d hide %X %.1f s' % (x.u32(0x82F3437C), x.u32(0x82424BC8), x.f32(0x82F34380) / 60) for x in T.x]
def lst():
    c = T.chr(0)
    if not c: return 0, 'gone'
    a = h.u32(c[1] + 0x104); best = [k for k in LISTS if k <= a < k + 0x140]
    b = max(best) if best else a
    return b, LISTS.get(b, '%08X' % b)
def hp():
    c = T.chr(0)
    return None if not c else (round(h.f32(c[1] + 0xFC), 1), round(h.f32(c[1] + 0x100), 1))
def watch():
    f0, c0, l0 = None, None, None
    while not T.over():
        try:
            f = T.flags(); c = (h.u32(0x82F1F920), g.u32(0x82F1F920)); l = lst()[1]
            if None in f: time.sleep(.2); continue
            t = time.time() - T.t0
            if f != f0:
                ch = [n for b, n in NAMES.items() if f0 is None or (f[0] ^ f0[0]) & b or (f[1] ^ f0[1]) & b]
                if ch: print('    FLAGS  %6.1f s host %08X guest %08X %s' % (t, f[0], f[1], ch), flush=True)
                f0 = f
            if c != c0:
                print('    CAMERA %6.2f s host %d guest %d, Bonds on host %s, on guest %s' % (t, c[0], c[1], [[round(v) for v in bpos(h, i)] for i in (0, 1)], [[round(v) for v in bpos(g, i)] for i in (0, 1)]), flush=True); c0 = c
            if l != l0: print('    TREVELYAN %6.1f s %s, health used %s, at %s' % (t, l, hp(), T.chr(0) and [round(v) for v in T.chr(0)[2]]), flush=True); l0 = l
        except (TypeError, ZeroDivisionError, IndexError): pass
        time.sleep(.05)
threading.Thread(target=watch, daemon=True).start()
def dead(w): return T.x[w].u32(player(T.x[w], w) + 480)
def alive_bond(w):
    if not dead(w): return False
    time.sleep(3)
    for k in range(8):
        T.x[w].send('START'); time.sleep(1.4)
        if not dead(w): break
    T.say('Bond', w, 'came back', not dead(w), 'at', [round(v) for v in bpos(T.x[w], w)], 'on the other PC', [round(v) for v in bpos(T.x[1 - w], w)]); time.sleep(1); return True
def kill(w):
    T.god(w, False); time.sleep(.5)
    for k in range(8):
        T.x[w].send('HARM=2')
        if T.wait(lambda: dead(w), 1.3) is not None: break
    T.say('Bond', w, 'dead', dead(w), 'after', k + 1, 'hits'); T.shot('dead%d' % w)
def roomlist(): print('ROOMLIST', subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True, timeout=60).stdout.strip()[-400:], flush=True)
P.report('start'); T.gun(0); T.gun(1)
if FALL:  # under the antenna: the level's own "Bond falls" branch (list 1005, pad 0x93)
    w = who(FALL); T.god(w, False); T.say('Bond', w, 'dropped at pad 147'); warp(T.x[w], 147); t = time.time()
    while time.time() - t < 25 and not T.over():
        T.say('  y %s, dead %s, cameras %d/%d, match %d/%d' % (round(bpos(T.x[w], w)[1]) if player(T.x[w], w) else None, dead(w), h.u32(0x82F1F920), g.u32(0x82F1F920), h.u32(0x830878DC), g.u32(0x830878DC)))
        if int(time.time() - t) in (2, 5, 9, 14): T.shot('fall%d' % int(time.time() - t))
        time.sleep(1.5)
    if T.over() or 7 in (h.u32(0x82F1F920), g.u32(0x82F1F920)):
        print('debrief reached:', T.ending('fallend', 60)); P.report('end'); print('crashes:', T.crashed()); sys.exit()
    alive_bond(w); T.god(w, True); P.report('after the fall')
# the clock and the console
T.say('Trevelyan at his place after', T.wait_flag(0x400, 60, both=True)); T.shot('text1')
T.say('clock started after', T.wait(lambda: h.u32(0x82F3437C) == 1 and g.u32(0x82F3437C) == 1, 15), clock()); T.shot('clock')
if FAIL == 'time':
    T.say('time out after', T.wait_flag(0x800, 200, both=True), clock()); T.shot('timeout'); P.report('time out')
else:
    C = (1175, 100, -312); pads = [p[1] for p in pads_near(g, C[0], C[2], 80, 500, y=C[1], dy=150)][:4]
    T.say('console by the guest:', T.shoot_obj(1, 0, C, pads), 'host/guest', T.both_destroyed(0)); time.sleep(.8); T.shot('console')
    T.say('clock', clock(), T.flagtext()); P.report('console')
for w in {'guest': (1,), 'host': (0,), 'both': (1, 0)}.get(DIE, ()):
    kill(w); alive_bond(w); T.god(w, True); T.gun(w); T.inv()
# the chase
t = time.time(); n = 0; k = 0
while time.time() - t < 420 and T.alive(0) and lst()[0] not in (0x82CF3E20, 0x82CF3D90, 0x82CF3DA4, 0x82CF3DD0, 0x82CF4570):
    w = k % 2; k += 1; x = T.x[w]; q = T.chr(0)[2]
    pads = pads_near(x, q[0], q[2], 150, 900, y=q[1], dy=160) or pads_near(x, q[0], q[2], 150, 1200, y=q[1], dy=400)
    if not pads: time.sleep(.5); continue
    warp(x, pads[k // 2 % min(3, len(pads))][1], face=(q[0], q[2])); time.sleep(.3); a = hp()
    T.snipe(w, 0, shots=5, gap=.3); b = hp()
    if a != b: T.say('Bond', w, 'hit Trevelyan', a, '->', b, lst()[1], T.chrtext(0)[:170])
    if k % 8 == 1: T.shot('chase%d' % k)
    if x.u32(player(x, w) + 480): alive_bond(w)
T.say('chase over after %.0f s:' % (time.time() - t), lst(), hp(), T.flagtext()); P.report('chase')
# the last platform
x = T.x[END]; T.gun(END); warp(x, 115, face=(-38, 64)); T.say('end Bond by the shaft; copies together after', T.settle(END)); T.shot('shaft')
T.say('Trevelyan below after', T.wait(lambda: lst()[0] in (0x82CF3DA4, 0x82CF4570) or not T.alive(0), 60), lst(), T.chrtext(0)[:200])
if DOWN: kill(who(DOWN)); time.sleep(4)
TR, FELL = [], []
def pos(w):
    try: return [round(v) for v in bpos(T.x[w], w)]
    except (TypeError, IndexError): return None
def trace():
    while not T.over():
        p, c = pos(END), None
        try: c = T.chr(0)
        except (TypeError, IndexError): pass
        try: r = (p, c and [round(v) for v in c[2]], c and (h.u8(c[1] + 7), hp()))
        except (TypeError, IndexError): continue
        if p and (not TR or TR[-1][1:] != r): TR.append((time.strftime('%H:%M:%S') + ('%.2f' % (time.time() % 1))[1:],) + r)
        time.sleep(.05)
threading.Thread(target=trace, daemon=True).start()
def down(w):
    if arg('foot', ''):  # from the platform by the shaft through the hole Trevelyan uses, without a warp into the last room
        warp(T.x[w], 150, face=(-25, 200)); T.settle(w); log = []
        for q in ((-25, 200), (-30, 205), (-20, 190), (-38, 150)):
            T.go(w, [q], near=12, secs=4, done=lambda: pos(w) and pos(w)[1] < -1300, log=log)
            if pos(w) and pos(w)[1] < -1300: break
        T.wait(lambda: pos(w) and -2700 < pos(w)[1] < -2380, 8)
        T.say('down on foot:', pos(w), 'on the other PC', [round(v) for v in bpos(T.x[1 - w], w)], 'way', log[::6][-14:])
        if pos(w) and pos(w)[1] < -1300: return
        T.say('NOT down on foot, so by warp')
    warp(T.x[w], 116, face=(-42, -64)); T.say('end Bond below; copies together after', T.settle(w), pos(w))
down(END); roomlist(); T.shot('below')
if arg('still', ''): time.sleep(12); T.say('stood still 12 s', pos(END))
def scenepics():
    while h.u32(0x82F1F920) != 7 and g.u32(0x82F1F920) != 7:
        if T.over(): return
        time.sleep(.03)
    for j in range(16): T.shot('sc%02d' % j); print('    scene picture %d at %s' % (j, time.strftime('%H:%M:%S')), flush=True); time.sleep(.15)
threading.Thread(target=scenepics, daemon=True).start()
def deathtrace():
    i = next((i for i in range(len(TR) - 1, -1, -1) if TR[i][3] and TR[i][3][0] not in (4, 5)), 0)
    print('    TRACE of Trevelyan before his death (clock, Bond, Trevelyan, (action, health)):'); [print('     ', r) for r in TR[max(0, i - 40):i + 8]]
SPOT = (-36, 120); t = time.time(); gone = None  # back to the middle after every push
while time.time() - t < 240 and not T.over() and h.u32(0x82F1F920) != 7 and g.u32(0x82F1F920) != 7:
    me = pos(END)
    if me is None: time.sleep(.2); continue
    if dead(END) or me[1] < -2700:
        T.say('end Bond FELL at', me, 'cameras %d/%d match %d/%d' % (h.u32(0x82F1F920), g.u32(0x82F1F920), h.u32(0x830878DC), g.u32(0x830878DC)))
        i = next((i for i in range(len(TR) - 1, -1, -1) if TR[i][1][1] > -2600), 0)
        print('    TRACE before the fall (clock, Bond, Trevelyan):'); [print('     ', r) for r in TR[max(0, i - 45):i + 4]]
        FELL.append(me); T.shot('fell%d' % len(FELL)); T.god(END, False)  # god mode kept him alive at the bottom for good; a player dies there
        T.wait(lambda: dead(END), 15); T.say('dead', dead(END), 'the other one', dead(1 - END))
        if alive_bond(END): T.god(END, True); T.gun(END); down(END)
        continue
    if me[1] > -1900:  # back up top: down again when he is below or gone, else after him here
        q = T.chr(0)
        if not T.alive(0) or not q or q[2][1] < -1300: down(END); continue
        pads = pads_near(T.x[END], q[2][0], q[2][2], 150, 1200, y=q[2][1], dy=400)
        if pads: warp(T.x[END], pads[0][1], face=(q[2][0], q[2][2]))
        T.say('Trevelyan is up at', [round(v) for v in q[2]]); T.snipe(END, 0, shots=4, gap=.3); continue
    if not T.alive(0):
        if gone is None: gone = time.time(); deathtrace(); T.say('Trevelyan is down; end Bond at', me)
        time.sleep(.2); continue
    if not arg('nowalk', '') and math.hypot(me[0] - SPOT[0], me[2] - SPOT[1]) > 60: T.go(END, [SPOT], near=35, secs=1.2)
    c = hp(); T.snipe(END, 0, shots=1, gap=.3); d = hp()
    if c != d: T.say('Bond', END, 'hit', c, '->', d, lst()[1], 'standing at', pos(END))
if gone is None: deathtrace()
T.say('last stand over: falls', len(FELL), T.chrtext(0)[:160], T.flagtext()); T.shot('trevdead')
time.sleep(8)
print('debrief reached:', T.ending('end', 60)); P.report('end'); print('crashes:', T.crashed())
