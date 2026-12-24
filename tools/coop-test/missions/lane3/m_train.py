# m_train.py: Train on 00 Agent, end to end: brakes, the guest frees Natalya in the last carriage (one head shot at
# Ourumov), cuts the hatch with the watch laser while she cracks the password, both leave by the hatch, end on both PCs.
# NET_STAGE=25 bash coopn.sh 2 tr --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
# python -I m_train.py $TOOLS $M $R <tag> [brakes=guest|host|cmd]   (guest: brake 8 by the host, the rest by the guest)
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P
mode = ([a[7:] for a in sys.argv if a.startswith('brakes=')] or ['guest'])[0]
T.wait_play(); T.tags(48)
BR = {8: (-1368, 212, -313), 9: (-4338, 212, -313), 10: (-7360, 212, -323), 11: (-7746, 212, -67),
      12: (-13579, 212, -83), 13: (-13875, 212, -306)}
PADS_BR = {8: [1, 187], 9: [185, 5, 6], 10: [173, 20, 172], 11: [146, 51, 147], 12: [52, 122, 120], 13: [93, 52, 89]}
print('guns:', T.gun(0), T.gun(1))
for t, pos in BR.items() if mode != 'none' else ():
    who = 0 if (t == 8 or mode != 'guest') else 1
    if mode == 'cmd':
        T.x[who].send('CVAR=ge_coop_test_obj_tag=%d' % t); time.sleep(1.5); how = 'test command'
    else:
        how = T.shoot_obj(who, t, pos, PADS_BR[t], tries=8, fire=1)
    time.sleep(0.6)
    T.say('brake', t, 'by', who, how, '| destroyed host/guest', T.both_destroyed(t))
P.report('brakes')
if 'death' in sys.argv:  # the guest dies mid-mission with god off, comes back with START and plays on
    P.log_lines('COOPB', 'carries', 1); T.inv()
    T.god(1, False); time.sleep(.5); g.send('HARM=2')
    for k in range(4):  # one hit can leave a little health: START would open the pause menu then
        if T.wait(lambda: g.u32(player(g, 1) + 480) != 0, 3) is not None: break
        g.send('HARM=2')
    T.say('guest dead after', T.wait(lambda: g.u32(player(g, 1) + 480) != 0, 8), 's; on the host PC', h.u32(player(h, 1) + 480)); T.shot('dead')
    time.sleep(4); T.say('state', g.u32(player(g, 1) + 480), h.u32(player(h, 1) + 480))
    for k in range(6):
        if g.u32(player(g, 1) + 480) == 0: break
        g.send('START'); time.sleep(1.5)
    time.sleep(1.5)
    T.say('guest back after', k + 1, 'START; dead', g.u32(player(g, 1) + 480), 'host PC', h.u32(player(h, 1) + 480), 'at', [round(v) for v in bpos(g, 1)], 'host PC', [round(v) for v in bpos(h, 1)], 'health %.2f' % g.f32(player(g, 1) + 484))
    T.god(1, True); T.inv(); P.report('respawned'); T.shot('back'); print('gun', T.gun(1))
NAT, XEN, OUR, TREV = 70, 72, 71, 69
DOOR = 0x4470AFDC


def locks(x):
    out, p, n = [], x.u32(PROPS), 0
    while p and n < 4000:
        if x.u8(p) == 1:
            o = x.u32(p + 8)
            if o and x.u8(o + 3) == 3 and x.u32(o + 4) >> 16 == 119 and not x.u8(o + 2) & 0x80:
                out.append((p, o, (x.f32(p + 12), x.f32(p + 16), x.f32(p + 20)), x.f32(o + 112)))
        p = x.u32(p + 40); n += 1
    return out


def doorst():
    return 'hatch door host: st %d rt %08X open %.2f | guest: st %d rt %08X open %.2f' % (
        h.s32(DOOR + 0xBC), h.u32(DOOR + 100), h.f32(DOOR + 0xB4), g.s32(DOOR + 0xBC), g.u32(DOOR + 100), g.f32(DOOR + 0xB4))


# the host lines up on Xenia from pad 191 (more than 250 from pad 82: nobody is provoked), the guest comes in at pad 194 and shoots
# Ourumov at once; both fire together. Xenia dead before the shutters close (about 3 s) = the countdown starts 15 s later.
XENIA = 'xenia' in sys.argv  # needs the far shutter open (build cb777cf on)
# Pad 191 is the calm place: more than 250 from pad 82 and not in pad 88's room (pad 94 is: both provoke Trevelyan). Ourumov
# first: a hit on Xenia sets 0x800 and Ourumov shoots Natalya on that. Then Xenia, 5.6 degrees beside him, before the shutters close
warp(g, 191, face=(-15651, -240)); time.sleep(0.3)
T.say('guest at Ourumov: err', T.aim(1, lambda: T.head(1, OUR), tol=0.1), T.flagtext()); t9 = time.time()
g.send('FIRE=2'); time.sleep(0.4)
n1 = 'first burst' if not T.alive(OUR) else T.snipe(1, OUR, shots=12, gap=0.15); T0 = time.time()
n2 = T.snipe(1, XEN, shots=8, gap=0.2) if XENIA else None
T.say('Ourumov dead', not T.alive(OUR), 'shots', n1, 'in %.1f s;' % (T0 - t9), 'Xenia shots', n2, T.flagtext())
T.say('Xenia', T.chrtext(XEN), 'Trevelyan', T.chrtext(TREV), 'after %.1f s' % (time.time() - T0), T.flagtext())
T.say(T.chrtext(NAT)); T.shot('freed')
time.sleep(0.5)
if not T.alive(NAT):
    print('RESCUE FAILED: Natalya shot at the start'); sys.exit(3)
# the host comes in and covers: real shots at every guard that gets near, while the guest cuts
STOP = threading.Event()
kills = []


def cover():
    while not STOP.is_set():
        me = bpos(h, 0)
        if me[0] is None:
            return
        near = sorted((d2(c[2], me), h.u32(c[1]) >> 16) for c in chrs(h) if c[3] not in (4, 5) and d2(c[2], me) < 900
                      and abs(c[2][1] - me[1]) < 250 and h.u32(c[1]) >> 16 not in (NAT, TREV))
        if not near:
            time.sleep(0.3); continue
        n = T.snipe(0, near[0][1], shots=3)
        if n is not None:
            kills.append(near[0][1])


FAR = 'far' in sys.argv  # the host goes back to the front of the train: the guest is Natalya's nearest Bond (a hit pushes a Bond about 240: original)
warp(h, 1 if FAR else 94, face=(-14880, -193)); time.sleep(0.3); T.say('host now at', [round(v) for v in bpos(h, 0)])


def drift():
    """The host sends no move stick here: every step he makes is printed, with who stands near and his hits."""
    last = bpos(h, 0)
    while not STOP.is_set() and not T.over():
        time.sleep(0.25)
        try:
            me = bpos(h, 0); d = math.dist(me, last)
            if d > 15:
                near = sorted((round(d2(c[2], me)), h.u32(c[1]) >> 16, c[3]) for c in chrs(h) if d2(c[2], me) < 120)
                gm = bpos(g, 0)
                print('    HOST MOVED %.0f units at %.1f s: %s -> %s, on the guest PC %s, chrs near (dist, id, act) %s, hand %s' % (
                    d, time.time() - T0, [round(v) for v in last], [round(v) for v in me], [round(v) for v in gm], near[:4], T.hand(0)), flush=True)
                last = me
        except TypeError:
            return


threading.Thread(target=drift, daemon=True).start()
cov = threading.Thread(target=cover, daemon=True); cov.start()
print('laser in hand:', hold(g, 1, 23, 'Y'))
warp(g, 189, face=(-15047, -80)); me = bpos(g, 1)
T.say('at', [round(v) for v in me], len(locks(g)), 'locks;', doorst())
g.send('FIRE=1'); time.sleep(0.8)
# where the 20 tabs of the hatch are (measured with lz.py: the locks' own positions are not where they are drawn)
TABS = [(-15070, -91), (-15058, -91), (-15046, -91), (-15030, -91), (-15022, -91), (-15006, -80), (-15006, -68), (-15006, -60),
        (-15006, -44), (-15006, -36), (-15006, -27), (-15028, -24), (-15038, -24), (-15050, -24), (-15062, -24), (-15076, -24),
        (-15077, -38), (-15077, -50), (-15077, -66), (-15077, -76)]
def total():
    return sum(l[3] for l in locks(g)) + 1500 * (20 - len(locks(g)))


SPREAD = [(0, 0), (3, 3), (-3, -3), (5, 0), (-5, 0), (0, 5), (0, -5), (8, 0), (-8, 0), (0, 8), (0, -8)]
todo, broke = list(TABS), []
for rnd in range(5):
    for x, z in list(todo):
        if not locks(g) or time.time() - T0 > 76:
            break
        k, lim = 0, 2 if rnd == 0 else len(SPREAD)
        while k < lim and time.time() - T0 < 76:
            left, was = {l[1]: l[2] for l in locks(g)}, total()
            q = (x + SPREAD[k][0], 198, z + SPREAD[k][1])
            me = bpos(g, 1)
            if me[0] is not None and math.hypot(me[0] + 15140, me[2] + 53) > 45:  # pushed out of the laser's reach by a hit
                T.say('guest back to the hatch from', [round(v) for v in me]); warp(g, 189, face=(-15047, -80)); time.sleep(.2)
            T.aim(1, q, tol=0.35, steps=12); g.send('FIRE=2'); time.sleep(0.42)
            gone = [v for o, v in left.items() if o not in {l[1] for l in locks(g)}]
            if gone:
                broke.append(((q[0], q[2]), [(round(v[0]), round(v[2])) for v in gone]))
                todo.remove((x, z))
                break
            if total() == was:
                k += 1
    T.say('round', rnd, 'locks left guest %d host %d' % (len(locks(g)), len(locks(h))), 'tabs left', todo, 'left at',
          [(round(l[2][0]), round(l[2][2])) for l in locks(g)], 'host killed', kills, T.flagtext())
    if rnd == 0:
        T.shot('cut0')
        if len(locks(g)):
            T.cap('left')
    if not locks(g) or time.time() - T0 > 76:
        break
print('broke:', broke)
T.say('locks left guest %d host %d' % (len(locks(g)), len(locks(h))), 'after %.0f s' % (time.time() - T0), doorst())
def at(who):
    v = bpos(T.x[who], who) if player(T.x[who], who) else (None,)
    return [round(c) for c in v] if v[0] is not None else 'no player'


if 'exittest' in sys.argv:  # only the way out of the pit, at once
    exec(open(sys.argv[3] + '/exitpart.py').read()); sys.exit()
# the hatch falls away with the last lock. Clear the carriage, then wait beside it for the password (leaving early makes Natalya follow without it)
STOP.set()
def clear(who, secs):
    """Real shots at every living guard near this Bond until none has been near for 1.5 s."""
    x, t4, quiet, n = T.x[who], time.time(), time.time(), []
    while time.time() - t4 < secs and time.time() - quiet < 1.5:
        me = bpos(x, who)
        near = sorted((d2(c[2], me), x.u32(c[1]) >> 16) for c in chrs(x) if c[3] not in (4, 5) and d2(c[2], me) < 700
                      and abs(c[2][1] - me[1]) < 250 and x.u32(c[1]) >> 16 not in (NAT, TREV))
        if near:
            quiet = time.time()
            if T.snipe(who, near[0][1], shots=2) is not None:
                n.append(near[0][1])
        else:
            time.sleep(.2)
    return n
T.shot('open'); hold(g, 1, 4, 'Y')
WAIT = ([int(a[5:], 16) for a in sys.argv if a.startswith('flag=')] or [0x20000])[0]  # flag=10000 on Agent / Secret Agent
DONE = threading.Event()
def ready(who):
    """Shoots who comes near and stands by the pit until the password is there."""
    while not DONE.is_set() and not T.over():
        got = clear(who, 4)
        if got: T.say('Bond', who, 'shot', got)
        T.go(who, [((-15190, -56), (-15030, -215))[1 - who]], near=30, secs=2)
rt = [threading.Thread(target=ready, args=(w,), daemon=True) for w in (0, 1)]; [r.start() for r in rt]
T.say('password flag after', T.wait_flag(WAIT, max(1, 95 - (time.time() - T0))), 's more; %.1f s since the rescue' % (time.time() - T0), T.flagtext())
DONE.set(); [r.join() for r in rt]; T.shot('leave')
OUTSIDE = [(-15022, -56), (-15015, 60), (-15007, 286), (-15600, 300), (-16300, 260), (-17200, 200), (-18276, 166)]
REST = [(-19681, 273), (-19907, 160), (-21300, 186), (-22723, 186)]
def nat():
    last = None
    while not T.over():
        try:
            c = T.chr(NAT); s = 'gone' if not c else 'list %04X act %d dmg %.1f at %s' % (0, c[3], h.f32(c[1] + 0xFC), [round(v) for v in c[2]])
            if s != last: print('    natalya %.1f s after the rescue: %s, flags %08X' % (time.time() - T0, s, h.u32(STAGE_FLAGS)), flush=True); last = s
        except TypeError: return
        time.sleep(1)
threading.Thread(target=nat, daemon=True).start()
def leave(who):
    log = []
    if not T.go(who, OUTSIDE[:2], near=70, secs=5, done=T.over, log=log) and bpos(T.x[who], who)[1] > 230:  # stuck in the carriage, not under it
        print('    Bond %d stuck at %s, back beside the hatch' % (who, at(who)), flush=True); warp(T.x[who], 189, face=(-15047, -80)); time.sleep(.3)
        T.go(who, OUTSIDE[:2], near=70, secs=5, done=T.over, log=log)
    ok = T.go(who, OUTSIDE[2:], near=70, secs=30, done=T.over, log=log)
    print('    Bond %d outside %s %.1f s after the rescue; way: %s' % (who, ok, time.time() - T0, log[::3]), flush=True)
lt = [threading.Thread(target=leave, args=(w,)) for w in (1, 0)]
lt[0].start(); time.sleep(.6); lt[1].start(); [t.join() for t in lt]
T.say('both outside:', [round(v) for v in bpos(h, 0)], [round(v) for v in bpos(g, 1)], T.chrtext(NAT), T.flagtext()); T.shot('outside'); P.report('outside')
import subprocess; print('ROOMLIST', subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True, timeout=60).stdout.strip()[-400:], flush=True)
# Natalya: wait until she is out of the train or dead, then on to the pad where the level ends (203)
T.wait(lambda: T.over() or not T.alive(NAT) or T.chr(NAT)[2][1] < 60, 25, .3)
T.say('Natalya', T.chrtext(NAT), 'alive', T.alive(NAT), '%.1f s after the rescue' % (time.time() - T0), T.flagtext()); T.shot('natalya')
log = []; ok = T.go(1, REST, near=70, secs=60, done=T.over, log=log)
T.say('guest at the end pad', ok, log[-3:], T.flagtext(), 'over', T.over())
print('debrief reached:', T.ending('end', 90))
P.report('end')
print('crashes:', T.crashed())
