# caverns.py <T> <M> <R> <tag> [phases]: Caverns (stage 39) in co-op from start to end.
#  i: what each PC has at the start   a: guest shoots pump controls 0,3 and 4-7, host 1,2   r: guest uses the radio (A)
#  s: guest kills scientists until the objective fails (own match: phases ise)
#  c: host shoots the master control (tag 8)   d: guest dies and comes back   e: guest takes the exit lift, ending, debrief
import sys, threading
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l4
from l4 import *
l4.AVOID.update((67, 68, 183, 184, 365, 366, 367, 369))   # the exit lift's room (pad 369): a Bond there ends the level
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
PH = sys.argv[5] if len(sys.argv) > 5 else 'idarce'
l4.ALLIES.update({8: 'Trevelyan'})
wait_fp(P)
settle(P)
tags = tagged(P, 60)
NEAR = 430 if 'm' in PH else 230   # m: from further off (a control's blast kills a Bond at 230, god mode or not)
SCI = (0x49, 0x4a, 0x4b, 0x54, 0x55)
def F(x=h): return x.u32(STAGE_FLAGS)
def until(cond, secs, note):
    T = time.time()
    while time.time() - T < secs:
        if cond(): say('OK', note, 'after %.1f s' % (time.time() - T), flags(P)); return True
        time.sleep(0.25)
    say('TIMEOUT', note, flags(P)); return False
def both(*fs):
    ts = [threading.Thread(target=f) for f in fs]
    [t.start() for t in ts]; [t.join() for t in ts]
def trev(n):
    say(n, 'Trevelyan host', chr_text(h, body=8), '| guest', chr_text(g, body=8))
PUMP = {0: (70, 12, 206), 3: (71, 216, 207), 1: (211, 10, 72), 2: (10, 211, 72),
        4: (150, 149, 59, 356), 5: (150, 149, 59, 356), 6: (80, 79, 319), 7: (357, 151, 61, 152), 8: (77, 167, 173, 181)}
def sci_dist(q):   # scientists near a place (host's copy), nearest first
    out = []
    for n in SCI:
        c = chr_by_num(h, n)
        if c and not is_dead(h, n): out.append((round(math.dist(c[2], q)), hex(n)))
    return sorted(out)
def sci_watch():   # says when each scientist dies, on which PC first
    seen = {}
    while h.stage() == 39:
        try:
            for w, y in (('host', h), ('guest', g)):
                for n in SCI:
                    if (w, n) not in seen and is_dead(y, n): seen[(w, n)] = 1; say('   ** scientist', hex(n), 'dead on the', w, flags(P))
        except Exception: pass
        time.sleep(0.3)
def scare(who, t):   # a burst into the ceiling, then time for the scientists beside the control to run
    x, q = (h, g)[who], tags[t][5]; a = [d for d in sci_dist(q) if d[0] < 400]
    if 'm' in PH or not a or destroyed(h, tags[t][0]): return
    warp(x, PUMP[t][0], face=(q[0], q[2])); still(x, who); b = bondpos(x, who)
    snap(x, who, 2 * b[0] - q[0], b[1] + 500, 2 * b[2] - q[2])   # away from them: over the control it went through their heads
    x.send('FIRE=20'); T = time.time()
    while time.time() - T < 9 and any(d[0] < 400 for d in sci_dist(q)): time.sleep(0.3)
    say('   warning shots at control', t, 'near before', a, 'after %.1f s' % (time.time() - T), sci_dist(q)[:3])
def shoot(who, *ts):
    for t in ts:
        x, o, q = (h, g)[who], tags[t][0], tags[t][5]
        scare(who, t)
        for pad in PUMP[t][:2]:   # from close by: the first burst usually does it
            if destroyed(h, o): break
            warp(x, pad, face=(q[0], q[2])); walk_to(x, who, q[0], q[2], near=NEAR, steps=8); still(x, who)
            for dy in (0, 25, -20, 45):
                snap(x, who, q[0], q[1] + dy, q[2]); x.send('FIRE=12'); time.sleep(0.8)
                if destroyed(h, o): break
        if destroyed(h, o): time.sleep(0.6); say('control', t, 'by', 'guest' if who else 'host', 'destroyed on host', destroyed(h, o), 'guest', destroyed(g, o))
        else:
            r = shoot_obj(P, who, tags[t][0], tags[t][5], PUMP[t], name='control %d' % t, shots=2)
            say('control', t, 'by', 'guest' if who else 'host', r)
threading.Thread(target=sci_watch, daemon=True).start()
if 'i' in PH:
    say('alive', alive_chrs(h), alive_chrs(g), 'inv', inv(h, 0), inv(g, 1), ammo(h, 0)[:4], ammo(g, 1)[:4])
    for t in range(14): say('tag', t, 'type', tags[t][1], 'model', tags[t][2], tags[t][5], 'state', hex(h.u8(tags[t][0] + 2)), hex(g.u8(tags[t][0] + 2)))
    say('scientists', [(hex(n), bool(chr_by_num(h, n)), bool(chr_by_num(g, n))) for n in SCI]); trev('start'); P.shot('start'); P.report('start')
if 'm' in PH:   # TEST SHORTCUT: the scientists survive the controls' blasts (damage field far below 0 in both copies' memory)
    from poke import Poker
    import struct
    for x in (h, g):
        k = Poker(x)
        for n in SCI:
            c = chr_by_num(x, n)
            if c: k.write(c[1] + 0xFC, struct.pack('>f', -1000.0))
    say('scientists protected', [(hex(n), chr_text(h, num=n)[-14:], chr_text(g, num=n)[-14:]) for n in SCI])
if 'a' in PH:
    both(lambda: shoot(1, 0, 3), lambda: shoot(0, 1, 2))
    for k in range(3):   # a control the first volleys missed
        left = [t for t in (0, 1, 2, 3) if not destroyed(h, tags[t][0])]
        if left: say('again', left); shoot(1 if k & 1 else 0, *left)
    P.report('inlet pump controls'); trev('after the inlet controls')
    shoot(1, 4, 5, 6, 7)
    P.report('outlet pump controls'); trev('after the outlet controls'); P.shot('outlet')
if 'r' in PH:
    for t, pads in ((9, (171, 172, 170)), (10, (48, 172)), (11, (172, 171)), (12, (48, 172))):
        if F() & 0x400000: break
        o = tags[t]
        for pad in pads:
            warp(g, pad, face=(o[5][0], o[5][2]))
            walk_to(g, 1, o[5][0], o[5][2], near=75, steps=6); e = snap(g, 1, *o[5])
            g.send('A'); time.sleep(2.5)
            say('radio tag', t, 'pad', pad, 'dist %.0f' % d2(bpos(g, 1), o[5]), 'aim %.1f %.1f' % e, flags(P))
            if F() & 0x400000: break
    P.shot('radio'); P.report('radio')
    say(P.log_lines('COOPA', 'prints text', 3))
if 'c' in PH:
    shoot(0, 8); P.report('master control'); trev('after the master control')
if 'd' in PH:
    for x in (h, g): x.send('CVAR=ge_coop_test_god=false')
    time.sleep(0.5); a = inv(g, 1); say('guest before', a, ammo(g, 1)[:10])
    g.send('HARM=2'); time.sleep(9); say('dead', health(g, 1), 'host sees', health(h, 1))
    for k in range(4):
        g.send('START'); time.sleep(4)
        if health(g, 1)[1] == 0: break
    say('after START x%d' % (k + 1), health(g, 1), 'host sees', health(h, 1), [round(v) for v in bpos(g, 1)], inv(g, 1), ammo(g, 1)[:10])
    for x in (h, g): x.send('CVAR=ge_coop_test_god=true')
if 's' in PH:   # the known failure: more than two scientists killed (a match of its own: 'ise')
    for n in SCI:
        say('scientist', hex(n), chr_text(h, num=n), '| guest', chr_text(g, num=n))
        hunt(P, 1, [n], secs=40)
        time.sleep(1.5); say('   dead on host', is_dead(h, n), 'guest', is_dead(g, n), flags(P), 'text', P.log_lines('COOPA', 'prints text', 1)); P.report('scientist %x' % n)
        if F() & 0x1000000: break
if 'e' in PH:
    P.report('before the exit')
    def scene():   # the lift doors (tags 38, 39) and the Bonds' bodies while the closing scene plays
        T = None; last = None; lb = None
        def body(y, i):   # one Bond's body on one PC
            pl = player(y, i); pr = y.u32(pl + 428); c = y.u32(pr + 8)
            return 'B%d (%.0f, %.0f, %.0f) act %d hidden %X prop %08X fade %d raw %s dead %d' % (i, *bpos(y, i), y.u8(c + 7), y.u32(c + 0x14), y.u32(pr), y.u8(c + 12), ' '.join('%08X' % y.u32(c + 4 * k) for k in range(8)), y.u32(pl + 480))
        while h.stage() == 39:
            if h.u32(CAM) == 7 and T is None: T = time.time()
            if T:
                s = ' | '.join('%s doors %.2f %.2f Bond hidden %s' % (n, y.f32(tags[38][0] + 0xB4), y.f32(tags[39][0] + 0xB4), bool(y.u32(y.u32(y.u32(player(y, i) + 428) + 8) + 0x14) & 0x400)) for y, n, i in ((h, 'host', 0), (g, 'guest', 1)))
                b = [n + ' PC: ' + body(y, 0) + ' | ' + body(y, 1) for y, n in ((h, 'host'), (g, 'guest'))]
                if lb is None or time.time() - lb > 1.4: lb = time.time(); [print('     ', z, flush=True) for z in b]
                if s != last: print('  scene %.1f s' % (time.time() - T), s, flush=True); last = s
            time.sleep(0.25)
    for k in range(4):   # a blast at the radio may have killed the guest
        if health(g, 1)[1] == 0: break
        g.send('START'); time.sleep(4)
    say('at the exit: guest', health(g, 1), 'host', health(h, 0), 'host PC sees guest', health(h, 1), 'guest PC sees host', health(g, 0))
    threading.Thread(target=scene, daemon=True).start()
    warp(g, 369); step(g)
    say('END', ending(P, 100, shots=(1, 3, 5, 7, 10, 14)))
    P.report('after')
say('civilian counts host PC', [h.u32(0x82F1FAB0 + 112 * i + 0x6C) for i in (0, 1)], 'respawns', P.log_lines('COOPA', 'GECOOP respawn', 4), P.log_lines('COOPB', 'GECOOP respawn', 4))
say('crashed', crashed(P))
