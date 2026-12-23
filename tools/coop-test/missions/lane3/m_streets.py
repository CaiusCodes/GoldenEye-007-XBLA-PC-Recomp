# m_streets.py: Streets end to end. bash play.sh 29 2 <tag> m_streets.py [walk] [die=guest|host|both] [end=guest|host] [down=guest|host] [idle=secs] [fail=valentin|time]
# The guest talks to Valentin (28 s near him), the host drives the tank, then the chase to pad 248 (walk = the whole way on foot by the leaving Bond).
# die=: killed once and back with START. down=: that Bond is killed just before the other leaves and stays down. idle=: stand far from Valentin first, watching the civilians' count.
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
from nav import Nav
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play()
def arg(k, d): return ([a[len(k) + 1:] for a in sys.argv if a.startswith(k + '=')] or [d])[0]
DIE, DOWN, FAIL, END = arg('die', ''), arg('down', ''), arg('fail', ''), 0 if arg('end', 'guest') == 'host' else 1
VAL = 31; EXIT = (13233, 3, 24672); NAMES = {0x400: 'warning 1', 0x800: 'warning 2', 0x1000: 'CIVILIANS FAILED', 0x4000: 'left', 0x8000: 'TIME OUT', 0x10000: 'Valentin timer', 0x20000: 'Valentin done', 0x40000: 'VALENTIN FAILED', 0x80000: 'Valentin told', 0x2000: 'civilian removed'}
def watch():
    """Every change of the script flags on either PC, and how many civilians each PC has."""
    last = (0, 0)
    while not T.over():
        f = T.flags()
        if None not in f and f != last:
            ch = [n for b, n in NAMES.items() if (f[0] ^ last[0]) & b or (f[1] ^ last[1]) & b]
            if ch != ['civilian removed']:
                print('    FLAGS %6.1f s host %08X guest %08X %s' % (time.time() - T.t0, f[0], f[1], ch), flush=True)
            last = f
        time.sleep(.15)
def camwatch():
    """When each PC's camera turns to the closing scene (7) and how far each PC thinks each Bond is from the exit pad then."""
    last = None
    while not T.over():
        try:
            c = (h.u32(0x82F1F920), g.u32(0x82F1F920))
            if c != last and last is not None:
                print('    CAMERA %6.2f s host %d guest %d; Bonds from pad 248 on host %s, on guest %s, flags %s' % (time.time() - T.t0, c[0], c[1], [round(d2(bpos(h, i), EXIT)) for i in (0, 1)], [round(d2(bpos(g, i), EXIT)) for i in (0, 1)], T.flagtext()), flush=True)
            last = c
        except (TypeError, ZeroDivisionError): pass
        time.sleep(.03)
threading.Thread(target=camwatch, daemon=True).start()
threading.Thread(target=watch, daemon=True).start()
def civs(): return [sum(1 for c in chrs(x) if x.u32(c[1]) >> 16 in (39, 40, 41) and c[3] not in (4, 5)) for x in T.x]
def alive_bond(w):
    x = T.x[w]
    if x.u32(player(x, w) + 480) == 0: return False
    time.sleep(3)
    for k in range(8):
        x.send('START'); time.sleep(1.4)
        if x.u32(player(x, w) + 480) == 0: break
    T.say('Bond', w, 'came back', x.u32(player(x, w) + 480) == 0, 'at', [round(v) for v in bpos(x, w)]); time.sleep(1); return True
def kill(w):
    x = T.x[w]; T.god(w, False); time.sleep(.5); 
    for k in range(8):  # a hit right after a guard's bullet does nothing (the game's own safe moment), so try again
        x.send('HARM=2')
        if T.wait(lambda: x.u32(player(x, w) + 480) != 0, 1.3) is not None: break
    T.say('Bond', w, 'dead', x.u32(player(x, w) + 480), 'after', k + 1, 'hits'); T.shot('dead%d' % w)
def clear(who, secs, r=900):
    """Real shots at guards (body 2, never civilians or Valentin) near this Bond."""
    x, t4, quiet, out = T.x[who], time.time(), time.time(), []
    while time.time() - t4 < secs and time.time() - quiet < .6 and not T.over():
        me = bpos(x, who)
        near = sorted((d2(k[2], me), x.u32(k[1]) >> 16) for k in chrs(x) if k[3] not in (4, 5) and x.u8(k[1] + 15) == 2 and d2(k[2], me) < r)
        if not near: time.sleep(.15); continue
        quiet = time.time()
        if T.snipe(who, near[0][1], shots=3, gap=.25) is not None: out.append(near[0][1])
        elif time.time() - t4 > secs / 2: break
    return out
P.report('start'); N = Nav(h, verbose=False, margin=110.0, reach=110, past=220)
for w in {'guest': (1,), 'host': (0,), 'both': (1, 0)}.get(DIE, ()):
    kill(w); alive_bond(w); T.god(w, True)
if arg('idle', ''):
    t = time.time()
    while time.time() - t < float(arg('idle', '')) and not T.over():
        time.sleep(15); T.say('idle; civilians host/guest', civs(), T.flagtext())
    P.report('idle')
if FAIL == 'time':
    T.say('waiting for the clock'); T.say('time out after', T.wait(lambda: T.flags()[0] & 0x8000 and T.flags()[1] & 0x8000, 260)); T.shot('timeout'); P.report('time')
# Valentin
V = T.chr(VAL); vp = V[2]; pads = pads_near(h, vp[0], vp[2], 150, 600); T.say('Valentin at', [round(v) for v in vp], 'pads', [p[:2] for p in pads[:4]] if pads else None)
alive_bond(1); T.gun(1); warp(g, pads[0][1], face=(vp[0], vp[2])); T.say('guest', round(d2(bpos(g, 1), vp)), 'from Valentin'); T.shot('valentin0')
if FAIL == 'valentin':
    T.say('Valentin shot:', T.snipe(1, VAL, shots=20), T.chrtext(VAL)); time.sleep(3); T.shot('valdead'); P.report('valentin dead')
else:
    t = time.time()
    while time.time() - t < 60 and not T.flags()[0] & 0x20000:
        v = T.chr(VAL)
        if v and d2(bpos(g, 1), v[2]) > 450: T.go(1, [(v[2][0], v[2][2])], near=300, secs=3)
        clear(1, 2, 700); time.sleep(.3)
        if time.time() - t > 14 and not getattr(T, 'mid', 0): T.mid = 1; T.shot('valentin1')
    T.say('Valentin done after %.0f s' % (time.time() - t), T.flagtext(), T.chrtext(VAL)); T.shot('valentin2'); P.report('valentin')
# the chase
x = T.x[END]; alive_bond(END); T.gun(END); t = time.time()
if 'walk' in sys.argv:
    k = 0
    while time.time() - t < 330 and d2(bpos(x, END), EXIT) > 1500 and not T.over():
        alive_bond(END); N.go(x, END, EXIT, near=1200, secs=14); got = clear(END, 5, 600); k += 1
        T.say('chase at', [round(v) for v in bpos(x, END)], 'shot', got, T.flagtext(), 'civilians', civs())
        if k in (2, 5, 9): T.shot('chase%d' % k)
else:
    warp(x, 169, face=(9700, 24120)); T.say('copies together after', T.settle(END), 's'); T.go(END, [(9750, 24130), (10900, 24170), (11700, 24280)], near=90, secs=20)  # pads 236 and 237 have a jeep on them
    T.say('at', [round(v) for v in bpos(x, END)])
import subprocess; print('ROOMLIST', subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True, timeout=60).stdout.strip()[-400:], flush=True)
if DOWN:
    w = 0 if DOWN == 'host' else 1; kill(w); time.sleep(4); T.say('Bond', w, 'down, state', [T.x[i].u32(player(T.x[i], w) + 480) for i in (0, 1)])
log = []; ok = T.go(END, [(12300, 24347), (EXIT[0], EXIT[2])], near=60, secs=15, done=lambda: bool((T.flags()[0] or 0) & 0x4000) or T.over(), log=log)
T.shot('exit')
if not T.flags()[0] & 0x4000 and not T.over(): N.go(x, END, EXIT, near=50, secs=30, stop=lambda: bool(T.flags()[0] & 0x4000))
T.say('left by Bond', END, log[-1:], T.flagtext())
for k in range(4): time.sleep(.9); T.shot('scene%d' % k)
print('debrief reached:', T.ending('end', 90)); P.report('end'); print('crashes:', T.crashed())
