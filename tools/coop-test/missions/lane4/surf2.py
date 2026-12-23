# surf2.py <T> <M> <R> <tag> [phases]: Surface 2 (stage 43) in co-op, start to real end. NET_STAGE=43, 00 Agent, god on.
#  i: start   c: host shoots console 0, guest console 1   v: guest shoots the four cameras (tags 3 4 6 8)   d: guest dies carrying the mission mine, respawns
#  h: guest throws the mine on the helicopter (tag 9), ~10 s countdown, blast   r: room lists   e: guest walks into the bunker, scene, debrief
#  failure run 'ifue': f: guest throws the mine on the snow (objective c fails)   u: guest uses a console with A (objective b fails 16 s later)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l4
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
PH = sys.argv[5] if len(sys.argv) > 5 else 'icvdhre'
l4.AVOID.update((3, 6, 7, 8, 9))   # the bunker's rooms: a Bond there ends the level
wait_fp(P); settle(P); T = tagged(P, 24)
def status(n): P.report(n)
def mines(x, item=29):   # every loose or stuck mine: (free/parent prop, place)
    out = []
    def walk(p, parent, depth):
        n = 0
        while p and n < 4000:
            if x.u8(p) == 4 and x.u32(p + 8) and x.u8(x.u32(p + 8) + 3) == 8 and x.u8(x.u32(p + 8) + 128) == item and not (parent and x.u8(parent) in (3, 6)):
                out.append(('on %08X' % parent if parent else 'free', [round(x.f32(p + 12 + 4 * i)) for i in range(3)]))
            c = x.u32(p + 36)
            if c and depth < 3: walk(c, p, depth + 1)
            p = x.u32(p + 40); n += 1
    walk(x.u32(PROPS), 0, 0); return out
if 'i' in PH:
    say('alive', alive_chrs(h), alive_chrs(g), 'inv', inv(h, 0), inv(g, 1))
    for t in sorted(T): print('   tag', t, 'type', T[t][1], 'model', T[t][2], 'pad', T[t][3], T[t][5], 'prop %08X' % T[t][4])
    P.shot('start'); status('start')
if 'c' in PH:
    for who, t in ((0, 0), (1, 1)):
        hold((h, g)[who], who, 5, 'Y')
        say('console', t, 'by', 'guest' if who else 'host', shoot_obj(P, who, T[t][0], T[t][5], (18, 274, 275, 19), name='console %d' % t, shots=2))
    status('consoles'); P.shot('consoles')
if 'v' in PH:
    hold(g, 1, 5, 'Y')
    for rnd in range(2):
        for t in (3, 4, 6, 8):
            if destroyed(h, T[t][0]): continue
            revive(P); hold(g, 1, 5, 'Y'); x, y, z = T[t][5]
            pads = [k for d, k, px, py, pz in pads_near(g, x, z, 60, 1500) if py < y + 80 and k not in l4.AVOID][:6]
            say('camera', t, 'by guest', shoot_obj(P, 1, T[t][0], T[t][5], pads, name='camera %d' % t, shots=2))
    status('cameras'); P.shot('cameras')
if 'd' in PH:
    revive(P); die(P, 1); status('guest respawned'); P.shot('respawned')
if 'h' in PH:
    revive(P); hx, hy, hz = T[9][5]
    say('mine in hand', hold(g, 1, 29, 'Y'), hand(g, 1), flags(P))
    warp(g, 232, face=(hx, hz)); walk_to(g, 1, hx, hz, near=330, steps=40)
    snap(g, 1, hx, hy - 100, hz); P.shot('heli_before'); g.send('FIRE=1'); time.sleep(2.5)
    say('mines: host', mines(h), 'guest', mines(g), 'helicopter prop %08X' % T[9][4], flags(P)); status('mine thrown'); P.shot('mine')
    warp(g, 232, face=(hx, hz)); t0 = time.time()
    say('0x800000 after', wait_flag(P, 0x800000, 25), 's'); time.sleep(4); P.shot('blast'); time.sleep(8)
    say('helicopter destroyed', destroyed(h, T[9][0]), destroyed(g, T[9][0]), 'tanks', [(destroyed(h, T[t][0]), destroyed(g, T[t][0])) for t in range(14, 20) if t in T]); status('helicopter'); P.shot('wreck')
if 'f' in PH:
    say('mine in hand', hold(g, 1, 29, 'Y')); snap(g, 1, bpos(g, 1)[0] + 200, bpos(g, 1)[1] - 120, bpos(g, 1)[2]); g.send('FIRE=1'); time.sleep(3)
    say('mine on the ground: host', mines(h), 'guest', mines(g), flags(P)); status('mine misplaced'); P.shot('misplaced')
if 'u' in PH:
    q = T[0][5]
    for pad in (18, 274, 275, 19):
        warp(g, pad, face=(q[0], q[2])); time.sleep(0.6); snap(g, 1, q[0], q[1] + 15, q[2]); g.send('A'); time.sleep(1.5)
        say('A at console 0 from pad', pad, 'dist %.0f' % d2(bpos(g, 1), q), flags(P))
        if wait_flag(P, 0x400000, 20): break
    status('console used'); P.shot('used')
if 'r' in PH: revive(P); say('alive', alive_chrs(h), alive_chrs(g)); rooms(P, 'before the exit')
if 'e' in PH:
    revive(P); say('at the exit', health(h, 0), health(g, 1)); scene_watch(P, 43)
    who = 0 if 'H' in PH else 1; x = (h, g)[who]; me = 'guest' if who else 'host'
    warp(x, 232, face=(0, 300)); together(P); walk_to(x, who, 0, 330, near=60, steps=60); walk_to(x, who, 0, 90, near=45, steps=20)
    say(me, 'at the bunker door', [round(v) for v in bpos(x, who)], door_text(P, T[10][0]))
    for k in range(4):
        snap(x, who, 0, bpos(x, who)[1] - 10, -200); x.send('A'); time.sleep(1.6)
        if x.f32(T[10][0] + 0xB4) > 0.3: break
    say('door after A x%d' % (k + 1), door_text(P, T[10][0])); P.shot('door'); walk_to(x, who, 0, -250, near=40, steps=20, done=lambda: bool(h.u32(STAGE_FLAGS) & 0x400))
    say(me, 'inside', [round(v) for v in bpos(x, who)], flags(P))
    if not h.u32(STAGE_FLAGS) & 0x400: warp(x, 3); step(x); say('SHORTCUT: warped onto pad 3')
    say('END', ending(P, 60, shots=()))
    status('after')
logs_check(P); say('crashed', crashed(P))
