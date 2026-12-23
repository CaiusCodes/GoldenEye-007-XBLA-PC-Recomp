# m_jungle.py: Jungle on 00 Agent, end to end. bash play.sh 37 2 <tag> m_jungle.py [quick] [die=guest|host|both] [end=guest|host] [natalya=dead]
# Seven drone guns and Xenia by real shots of the guest (gun 0 by the host), the nine crates with the guest's remote mines, out by the lift.
# quick: guns and crates by the test command (for checks of the ending). die=: those Bonds are killed once (god off, HARM=2) and come back first.
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.tags(48)
def arg(k, d): return ([a[len(k) + 1:] for a in sys.argv if a.startswith(k + '=')] or [d])[0]
QUICK, DIE, END = 'quick' in sys.argv, arg('die', ''), 0 if arg('end', 'guest') == 'host' else 1
DR = {0: (123, 268, -4627), 1: (5884, 488, -5377), 2: (6021, 783, -10549), 9: (14130, 993, -11519), 11: (18392, 772, -7367), 12: (22391, 1987, -5546), 10: (21567, 1987, -6497)}
PD = {0: [215, 264, 18], 1: [324, 73, 79], 2: [212, 420, 313], 9: [99, 128, 167], 11: [287, 434, 172], 12: [566, 537, 579], 10: [564, 559, 460]}
CR = {20: (22543, 1974, -6370), 21: (22385, 1976, -6560), 22: (22163, 1969, -6571), 23: (22258, 1979, -6476), 24: (22385, 1983, -6412), 25: (22511, 1974, -6497), 26: (22438, 1982, -6285), 27: (22099, 1972, -6391), 28: (22564, 1974, -6233)}
END_LIST = 0x82D43E18  # script 1002, the ending
def endlist(w):
    """Where a running script still points at the ending list (none = this PC's ending script has stopped)."""
    b = T.x[w].read(0x44600000, 0x180000) or b''
    k, out = b.find(END_LIST.to_bytes(4, 'big')), []
    while k >= 0:
        out.append('%08X' % (0x44600000 + k)); k = b.find(END_LIST.to_bytes(4, 'big'), k + 1)
    return out
def alive_bond(w):
    """Back into the game if this Bond is down (START, as a player does)."""
    x = T.x[w]
    if x.u32(player(x, w) + 480) == 0: return False
    time.sleep(3)
    for k in range(8):
        x.send('START'); time.sleep(1.4)
        if x.u32(player(x, w) + 480) == 0: break
    T.say('Bond', w, 'came back', x.u32(player(x, w) + 480) == 0, 'at', [round(v) for v in bpos(x, w)]); time.sleep(1); return True
def left(): return [sum(1 for t in CR if not T.both_destroyed(t)[w]) for w in (0, 1)]
def natwatch():
    """Natalya (chr 1) on the host: every change of her health, with the guards near her and how far each Bond is."""
    last = None
    while not T.over():
        try:
            c = T.chr(1)
            hp = None if not c else round(h.f32(c[1] + 0xFC), 1)
            if hp != last:
                near = [] if not c else sorted((round(d2(k[2], c[2])), h.u32(k[1]) >> 16, k[3]) for k in chrs(h) if k[1] != c[1] and k[3] not in (4, 5) and d2(k[2], c[2]) < 2500)[:4]
                print('    NATALYA %6.1f s damage %s -> %s act %s at %s, Bonds %s away, guards (dist, id, act) %s' % (time.time() - T.t0, last, hp, c and c[3], c and [round(v) for v in c[2]], c and [round(d2(bpos(h, i), c[2])) for i in (0, 1)], near), flush=True)
                last = hp
        except (TypeError, ZeroDivisionError): pass
        time.sleep(.1)
threading.Thread(target=natwatch, daemon=True).start()
T.say('ending script runs at: host', endlist(0), 'guest', endlist(1))
for w in {'guest': (1,), 'host': (0,), 'both': (1, 0)}.get(DIE, ()):
    x = T.x[w]; T.god(w, False); time.sleep(.5); x.send('HARM=2')
    T.say('Bond', w, 'killed after', T.wait(lambda: x.u32(player(x, w) + 480) != 0, 8)); T.shot('dead%d' % w); alive_bond(w); T.god(w, True)
    T.say('ending script runs at: host', endlist(0), 'guest', endlist(1), T.flagtext())
def clear(who, secs, r=1300):
    """Real shots at living guards near this Bond."""
    x, t4, quiet, out = T.x[who], time.time(), time.time(), []
    while time.time() - t4 < secs and time.time() - quiet < 1.0:
        me = bpos(x, who)
        near = sorted((d2(k[2], me), x.u32(k[1]) >> 16) for k in chrs(x) if k[3] not in (4, 5) and d2(k[2], me) < r and x.u32(k[1]) >> 16 not in (0, 1))
        if not near: time.sleep(.2); continue
        quiet = time.time()
        if T.snipe(who, near[0][1], shots=3, gap=.25) is not None: out.append(near[0][1])
        elif time.time() - t4 > secs / 2: break
    return out
if 'walk' in sys.argv:  # Natalya follows the guest on foot through the guards up to the first drone gun; the host stays at the start
    from nav import Nav
    N = Nav(h, verbose=False); T.gun(1); hp0 = [T.x[w].f32(player(T.x[w], w) + 484) for w in (0, 1)]
    for goal in ((-475, 114, -866), (139, 257, -2626), (202, 343, -4111)):
        t2 = time.time()
        while time.time() - t2 < 60 and d2(bpos(g, 1), goal) > 150:
            alive_bond(1); N.go(g, 1, goal, near=120, secs=9); got = clear(1, 8)
            if got: T.say('guest shot', got)
        c = T.chr(1); T.wait(lambda: T.chr(1) and d2(T.chr(1)[2], bpos(h, 1)) < 500, 25)
        T.say('guest at', [round(v) for v in bpos(g, 1)], 'Natalya', T.chrtext(1), 'to guest', round(d2(T.chr(1)[2], bpos(h, 1))) if T.chr(1) else None); T.shot('walk%d' % abs(goal[2]))
for t, c in DR.items():
    w = 0 if t == 0 else 1; x = T.x[w]
    if QUICK:
        x.send('CVAR=ge_coop_test_obj_tag=%d' % t); time.sleep(1.2)
    else:
        for pad in PD[t]:
            alive_bond(w); T.gun(w); warp(x, pad, face=(c[0], c[2])); time.sleep(.2)
            for n in range(9):
                T.aim(w, (c[0], c[1] + (45, 20, 70)[n % 3], c[2]), tol=.4, steps=15); x.send('FIRE=3'); time.sleep(.75)
                if all(T.both_destroyed(t)): break
            if all(T.both_destroyed(t)): break
    T.say('gun', t, 'by', w, 'destroyed host/guest', T.both_destroyed(t))
P.report('guns')
def xt():
    c = [T.chr(0, w) for w in (0, 1)]
    return ' | '.join('gone' if not k else 'act %d hp %.1f at %s' % (k[3], T.x[w].f32(k[1] + 0xFC), [round(v) for v in k[2]]) for w, k in enumerate(c))
n, t1 = 0, time.time(); T.gun(1)
while T.alive(0) and time.time() - t1 < 100:
    if alive_bond(1): T.gun(1)
    c = T.chr(0, 1); me = bpos(g, 1)
    if not c: time.sleep(.3); continue
    if d2(c[2], me) > 900 or abs(c[2][1] - me[1]) > 300:
        g.send('CVAR=ge_coop_test_warp_chr=11'); time.sleep(.8); g.send('L=0,-32767,25'); time.sleep(.4); continue
    T.aim(1, lambda: T.head(1, 0, 58), tol=.8, steps=8); g.send('FIRE=2'); time.sleep(.3); n += 1
T.say('Xenia dead', not T.alive(0), 'after %.0f s,' % (time.time() - t1), n, 'volleys;', xt()); time.sleep(1.5); T.shot('xenia'); P.report('xenia')
for rnd in range(4):
    if QUICK:
        for t in CR: g.send('CVAR=ge_coop_test_obj_tag=%d' % t); time.sleep(.9)
        break
    if left() == [0, 0]: break
    alive_bond(1); warp(g, 579, face=(22300, -6400)); T.go(1, [(22050, -5900), (22300, -6120)], near=60, secs=5)
    T.say('mine in hand', hold(g, 1, 29, 'Y') or hold(g, 1, 29, 'Y'))
    for t in (24, 28, 27, 21):
        if T.both_destroyed(t)[0]: continue
        c = CR[t]; T.aim(1, (c[0], c[1] + 40, c[2]), tol=1.0, steps=12); g.send('FIRE=1'); time.sleep(1.3)
    T.shot('mines'); g.send('L=0,-32767,70'); time.sleep(1.4)
    T.say('detonator', hold(g, 1, 30, 'Y') or hold(g, 1, 30, 'Y')); g.send('FIRE=1'); time.sleep(.6); T.shot('boom'); time.sleep(2.5)
T.say('crates left host/guest', left(), T.flagtext()); P.report('crates')
if arg('natalya', '') == 'dead':  # known failure: she dies = "Escort Natalya" fails
    g.send('CVAR=ge_coop_test_warp_chr=79'); time.sleep(1.5); T.gun(1); print('Natalya shot:', T.snipe(1, 1, shots=40, gap=.3)); T.say(T.chrtext(1)); time.sleep(3); T.shot('natdead'); P.report('natalya dead')
x = T.x[END]; W = END; alive_bond(W)
warp(x, 591, face=(18370, -2842)); D = P.tag_obj(31)
def door(): return ' '.join('%s open %.2f' % ('hg'[w], T.x[w].f32(D + 0xB4)) for w in (0, 1))
done = lambda: T.flags()[0] & 0x40000 or T.flags()[1] & 0x40000
T.go(W, [(18804, -2831), (18640, -2831)], near=40, secs=8); T.aim(W, (18529, 2086, -2789), tol=4, steps=10)
import subprocess; print('ROOMLIST', subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True, timeout=60).stdout.strip()[-400:], flush=True)
T.say('ending script runs at: host', endlist(0), 'guest', endlist(1))
for k in range(4):
    x.send('A'); time.sleep(1.8); T.say('A at the lift,', door()); T.go(W, [(18560, -2842), (18370, -2842)], near=30, secs=5, done=done)
    if done(): break
T.say('in the lift by Bond', W, [round(v) for v in bpos(x, W)], T.flagtext()); T.shot('lift')
print('debrief reached:', T.ending('end', 60)); P.report('end'); print('crashes:', T.crashed())
