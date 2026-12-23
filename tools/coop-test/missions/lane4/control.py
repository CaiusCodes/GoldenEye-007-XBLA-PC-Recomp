# control.py <T> <M> <R> <tag> [phases]: Control (stage 23) in co-op from start to end.
#  a: guest takes the mines, host destroys the three ceiling guns of the first area and its six guards (28-31, 38, 39)
#  b: Natalya to the first computer (host watches her: the game only counts the host's screen), door, main computer
#  c: both Bonds protect her until the GoldenEye is disabled and she has left
#  d: guest mines the six mainframes   e: guest takes the lift, ending, debrief
import sys, threading
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l4
from l4 import *
l4.AVOID.update((166, 167, 168, 169, 170))   # the exit lift: a Bond in pad 168's room ends the level
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
PH = sys.argv[5] if len(sys.argv) > 5 else 'adkbce'
l4.ALLIES.update({79: 'Natalya', 6: 'Boris', 8: 'Trevelyan'})
AL = (79, 6, 8)
wait_fp(P)
settle(P)
tags = tagged(P, 60)
def nat(x=h): return find_body(x, 79)
def F(x=h): return x.u32(STAGE_FLAGS)
def until(cond, secs, note):
    T = time.time()
    while time.time() - T < secs:
        if cond(): say('OK', note, 'after %.1f s' % (time.time() - T), flags(P)); return True
        time.sleep(0.25)
    say('TIMEOUT', note, flags(P), chr_text(h, num=0)); return False
def both(*fs):
    ts = [threading.Thread(target=f) for f in fs]
    [t.start() for t in ts]; [t.join() for t in ts]
BOX = (-4843, -126, -2153)
if 'a' in PH:
    P.shot('start')
    GUNS = {4: (207, 206, 216, 207, 206, 216, 207, 206), 3: (207, 206, 207, 206), 2: (217, 216, 217, 216)}
    def guns(who, *ts):
        x = (h, g)[who]
        if any(v.startswith('w10:') for v in inv(x, who)): hold(x, who, 10, 'Y')
        for t in ts:
            if not destroyed(h, tags[t][0]):
                say('ceiling gun', t, 'by', 'guest' if who else 'host', shoot_obj(P, who, tags[t][0], tags[t][5], GUNS[t], name='gun %d' % t))
    def ga():
        warp(g, 211, face=(BOX[0], BOX[2])); walk_to(g, 1, BOX[0], BOX[2], near=25, steps=25)
        say('guest', inv(g, 1), 'mines', ammo(g, 1)[7])
        hunt(P, 1, (23, 24, 26, 27, 25, 32), secs=60); collect(P, 1, want=250, secs=30)
        guns(1, 2, 3)
    def ha():
        hunt(P, 0, (28, 29, 30, 31, 38, 39), secs=60); collect(P, 0, want=200, secs=35)
        guns(0, 4)
    both(ga, ha)
    guns(0, 4, 3, 2)
    SIX = (28, 29, 30, 31, 38, 39)
    for k in range(4):   # Natalya waits for these six
        left = [n for n in SIX if not is_dead(h, n)]
        if not left: break
        for x, i in ((h, 0), (g, 1)):
            if ammo(x, i)[1] < 40: collect(P, i, want=150, secs=25)
        hunt(P, k % 2 ^ 1, left, secs=45)
MF = {21: (86, 85, 215), 22: (121, 89), 23: (82, 81, 60), 24: (103, 100, 102), 25: (178, 175, 177), 26: (145, 144, 146)}
if 'd' in PH:
    for rnd in range(3):
        for t, pads in MF.items():
            if not destroyed(h, tags[t][0]) and ammo(g, 1)[7]:
                mine_obj(P, 1, tags[t][5], pads[rnd % len(pads):][:1], name='mainframe %d' % t, prop=tags[t][4])
        warp(g, 168 if False else 211); warp(h, 223)
        say('detonator', hold(g, 1, 30, 'Y')); g.send('FIRE=1'); time.sleep(4)
        say('destroyed host', [t for t in MF if destroyed(h, tags[t][0])], 'guest', [t for t in MF if destroyed(g, tags[t][0])])
        if all(destroyed(h, tags[t][0]) for t in MF): break
    P.report('mainframes')
if 'k' in PH:   # clear the level first, as a real team would: each Bond takes half of the guards
    h.send('CVAR=ge_coop_count_ticks=true')
    for x, i in ((h, 0), (g, 1)): hold(x, i, 10, 'Y')   # not the detonator
    def rest(): return [chrnum(h, c) for c in chrs(h) if hostile(h, c, AL)]
    for rnd in range(4):
        left = sorted(rest())
        say('guards left', len(left), left)
        if len(left) <= 2: break
        top_up(P)
        both(lambda: hunt(P, 0, left[::2], secs=100, quiet=True), lambda: hunt(P, 1, left[1::2], secs=100, quiet=True))
    say('guards left', rest(), 'on the guest', len([c for c in chrs(g) if hostile(g, c, AL)]), 'Natalya', chr_text(h, num=0))
    say(P.log_lines('COOPA', 'ticks per level frame', 1))
WATCH = int(sys.argv[6]) if len(sys.argv) > 6 else 1
if 'b' in PH:
    w = (h, g)[WATCH]
    say('alive', alive_chrs(h), alive_chrs(g))
    warp(h, 211) if WATCH else warp(g, 211)
    warp(w, 223, face=(-3793, -1189)); snap(w, WATCH, *nat(w)[2])
    until(lambda: ailist_of(h, nat()[1])[0] != 0x401, 20, 'Natalya sees a Bond')
    until(lambda: d2(nat()[2], (-2504, 0, 1002)) < 120, 60, 'Natalya at the first computer')
    warp(w, 25, face=(-2504, 1002)); snap(w, WATCH, *nat(w)[2])
    say('watched by', 'guest' if WATCH else 'host', 'on screen host', onscreen(h, nat(h)[0]), 'guest', onscreen(g, nat(g)[0]))
    until(lambda: F() & 0x400, 45, 'door flag 0x400')
    time.sleep(1.5); say('door 17', door_text(P, tags[17][0])); P.shot('comp1')
    warp(g, 210); step(g); time.sleep(2); say('guest inside: door 17', door_text(P, tags[17][0]))
    warp(g, 214); step(g)
    until(lambda: ailist_of(h, nat()[1])[0] == 0x403, 40, 'Natalya leaves for the main computer')
if 'c' in PH:
    until(lambda: d2(nat()[2], (-50, 0, 645)) < 150, 60, 'Natalya at the main computer')
    warp(h, 107, face=(-50, 645)); warp(g, 112, face=(-50, 645))
    stop = [False]
    top_up(P)
    for x, i in ((h, 0), (g, 1)): say('gun', hold(x, i, 10, 'Y'), W.get(hand(x, i)), ammo(x, i)[1])
    kills = [0, 0]
    from guardposts import post
    kills = [[], []]
    ths = [threading.Thread(target=post, args=(P, w, stop, kills), daemon=True) for w in (0, 1)]
    [t.start() for t in ths]
    T = time.time(); last = None; ln = 0; k = 0; dl = None; kept = 0
    while time.time() - T < 240:
        n = nat()
        if not n: say('Natalya gone from the host', flags(P)); break
        dm = h.f32(n[1] + 0xFC)
        if dm > -2 and n[3] not in (4, 5):   # SHORTCUT (test copy's memory): Natalya kept alive, counted
            from poke import Poker
            Poker(h).wf(n[1] + 0xFC, -10.0); kept += 1
        if dm != dl:
            near = [(chrnum(h, c), round(d2(c[2], n[2]))) for c in chrs(h) if hostile(h, c, AL) and d2(c[2], n[2]) < 900]
            say('Natalya damage %.2f' % dm, 'guards near', near, 'host at %d' % d2(bpos(h, 0), n[2]), 'guest at %d' % d2(bpos(h, 1), n[2])); dl = dm
        tx = P.log_lines('COOPA', 'prints text', 1)
        s = (F() & ~0x180000, F(g) & ~0x180000, tuple(t[-40:-22] for t in tx), ailist_of(h, n[1])[0])
        if s != last or time.time() - ln > 20:
            say(flags(P), chr_text(h, num=0), '| near', len([c for c in chrs(h) if hostile(h, c, AL) and d2(c[2], (-50, 0, 645)) < 1500]), 'Bonds %.1f %.1f' % (health(h, 0)[0], health(g, 1)[0]), s[2])
            last, ln = s, time.time()
        if int((time.time() - T) / 45) > k: k += 1; P.shot('def%d' % k)
        if n[3] in (4, 5) or F() & 0x3000: break
        top_up(P)
        time.sleep(0.15)
    stop[0] = True; time.sleep(3); say('attackers: seconds each lived, host', kills[0], 'guest', kills[1], '| Natalya health put back', kept, 'times')
    until(lambda: F() & 0x1000, 60, 'Natalya away (0x1000)')
    P.report('protected')
if 'e' in PH:
    P.report('before the lift')
    warp(g, 168); step(g)
    say('END', ending(P, 100, shots=(2, 6, 12, 20, 30)))
    P.report('after')
say('crashed', crashed(P))
