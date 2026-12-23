# depot3.py <T> <M> <R> <tag> [phases]: Depot (stage 30) with THREE copies, start to real end: the third Bond (player 2) takes the key, dies with it, opens the safe, leaves by the train.
#  NET_STAGE=30 bash coopn.sh 3 <tag>, 00 Agent, god on. Made from depot.py: 'g' is the acting Bond's copy (W = 2). Phases as there; 'H'/'G' = the host / player 1 leaves.
#  i: start  k: guest takes the safe key (tag 0)  d: guest dies with it, respawns  s: guest opens the safe and takes the blueprint (tag 5)
#  m: host shoots mainframe 1, guest 2 and 3  w: guest (and host) destroy the 17 crates of the arms cache (tags 10-26)
#  t: guest kills the two guards of the train (14, 15) first (without it the closing scene is the shoot-out)  r: room lists
#  e: guest opens the train's door and steps in, scene, debrief ('H': the host leaves instead)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l4
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); W = 2; h, g = P.h, P.xs[W]; ME = NAME[W]
PH = sys.argv[5] if len(sys.argv) > 5 else 'ikdsmwre'
l4.AVOID.update((271, 273, 274, 275, 276, 277, 278, 279, 280, 281))   # the train: a Bond in pad 271's room ends the level
wait_fp(P); settle(P); T = tagged(P, 30)
def doors(x, q, r): return [(o, round(d2(pos, q)), [round(v) for v in pos], 'lock %X' % x.u32(o + 0x9C), 'open %.2f' % x.f32(o + 0xB4)) for p, t, o, ot, pos in props(x, (1,)) if d2(pos, q) < r]
def item(t): return [x_item(x, t) for x in P.xs]
def x_item(x, t):   # is the tagged thing still lying in the level on this PC?
    return any(o == T[t][0] for p, ty, o, ot, pos in props(x) if ty != 6) if t in T else None
if 'i' in PH:
    say('alive', [alive_chrs(x) for x in P.xs], 'inv', [inv(x, i) for x, i in P.xi()], [ammo(x, i)[:4] for x, i in P.xi()]); where(P, 'start')
    for t in sorted(T): print('   tag', t, 'type', T[t][1], 'model', T[t][2], 'pad', T[t][3], T[t][5], 'prop %08X' % T[t][4])
    for p, t, o, ot, pos in props(g, (1, 4, 43)): print('   type', ot, 'obj %08X' % o, [round(v) for v in pos], 'lock %X' % g.u32(o + 0x9C) if ot == 1 else '')
    for n in (14, 15): say('train guard', n, [chr_text(x, num=n) for x in P.xs])
    P.shot('start'); P.report('start')
if 'k' in PH:
    q = T[0][5]; say('safe key', q, 'lying on host/guest', item(0))
    for pad in near_pads(g, q, 0, 500, dy=200, n=5):
        if not x_item(g, 0): break
        warp(g, pad, face=(q[0], q[2])); walk_to(g, W, q[0], q[2], near=30, steps=14, done=lambda: not x_item(g, 0)); time.sleep(0.8)
        if x_item(g, 0): snap(g, W, *q); g.send('A'); time.sleep(1.2)
        say('from pad', pad, 'dist %.0f' % d2(bpos(g, W), q), 'lying', item(0), inv(g, W))
    P.shot('key'); P.report('safe key')
if 'd' in PH:
    revive(P); die(P, W); P.report('third respawned')
if 's' in PH:
    q = T[5][5]; say('blueprint', q, 'lying', item(5)); D = doors(g, q, 400); say('doors near', D)
    for pad in [262, 262, 262] + near_pads(g, q, 40, 500, dy=250, n=6):   # 262: the upper floor, by the safe
        if not x_item(g, 5): break
        warp(g, pad, face=(q[0], q[2])); time.sleep(0.6); walk_to(g, W, q[0], q[2], near=170, steps=4); snap(g, W, q[0], q[1] + 10, q[2]); g.send('A'); time.sleep(3)
        say('A at the safe from pad', pad, [round(v) for v in bpos(g, W)], 'dist %.0f' % d2(bpos(g, W), q), 'doors', [(d[1], d[3], d[4], 'every PC', [round(y.f32(d[0] + 0xB4), 2) for y in P.xs]) for d in doors(g, q, 400)])
        P.shot('safe'); walk_to(g, W, q[0], q[2], near=25, steps=8, done=lambda: not x_item(g, 5)); time.sleep(0.6)
        if x_item(g, 5): snap(g, W, *q); g.send('A'); time.sleep(1.2)
        say('   blueprint lying', item(5), inv(g, W))
    P.report('blueprint'); P.shot('blueprint')
if 'm' in PH:
    for who, t in ((0, 1), (1, 2), (2, 3)):
        revive(P); hold(P.xs[who], who, 4, 'Y'); q = T[t][5]
        say('mainframe', t, 'by', NAME[who], shoot_obj(P, who, T[t][0], q, near_pads(P.xs[who], q, 60, 700, dy=300, n=6), name='mainframe %d' % t, shots=3))
    P.report('mainframes'); P.shot('mainframes')
if 'w' in PH:
    cr = [t for t in range(10, 27) if t in T]; top_up(P)
    for rnd in range(4):
        for k, t in enumerate(cr):
            if destroyed(h, T[t][0]): continue
            who = k % 3; revive(P); top_up(P)
            say('crate', t, 'by', NAME[who], shoot_obj(P, who, T[t][0], T[t][5], near_pads(P.xs[who], T[t][5], 150, 700, dy=200, n=3), name='crate %d' % t, shots=3))
        if all(destroyed(h, T[t][0]) for t in cr): break
    say('crates destroyed', [sum(destroyed(x, T[t][0]) for t in cr) for x in P.xs], 'of', len(cr)); P.report('arms cache'); P.shot('cache')
if 't' in PH:
    say('train guards', hunt(P, W, [14, 15], secs=60))
if 'r' in PH: revive(P); together(P); compare(P, 'before the exit')
if 'e' in PH:
    who = 0 if 'H' in PH else 1 if 'G' in PH else W; x = P.xs[who]; me = NAME[who]; revive(P)
    for n in (14, 15): say('train guard', n, [chr_text(x, num=n) for x in P.xs])
    q = T[6][5]; say(me, 'to the train, door', q, door_text(P, T[6][0])); scene_watch(P, 30, extra=lambda: 'doors ' + '/'.join('%.2f' % y.f32(T[6][0] + 0xB4) for y in P.xs)); door_watch(P, 30, T[6][0])
    for k in range(4):   # from the platform: A at the seam between the two sliding doors
        warp(x, 270, face=(-1758, -412)); time.sleep(0.5)
        if x.f32(T[6][0] + 0xB4) > 0.3: break
        together(P); walk_to(x, who, -1758, -330, near=30, steps=10); snap(x, who, -1758, bpos(x, who)[1] - 10, -412); x.send('A'); time.sleep(1.5)
        say('A at the train door, dist %.0f' % d2(bpos(x, who), (-1758, 0, -412)), door_text(P, T[6][0]), flags(P))
        if x.f32(T[6][0] + 0xB4) > 0.3: break
    P.shot('train_door'); c = pad_pos(x, 271)
    walk_to(x, who, -1758, -500, near=30, steps=14, done=lambda: any(y.u32(CAM) == 7 or y.u32(MATCH) >= 8 for y in P.xs))
    say(me, 'in the train', [round(v) for v in bpos(x, who)], flags(P))
    if not wait_scene(P, 6): warp(x, 271); step(x); say('SHORTCUT: warped onto pad 271')
    say('END', ending(P, 60)); P.report('after')
logs_check(P); say('crashed', crashed(P))
