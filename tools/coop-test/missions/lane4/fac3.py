# fac3.py <T> <M> <R> <tag> [phases]: Facility (stage 34) with THREE copies, 00 Agent, start to real end. NET_STAGE=34 bash coopn.sh 3 <tag>, god on.
#  i: start  D: the third Bond makes Dr. Doak appear (pad 11's room), goes to him, gets the decoder on his own PC  l: guest enters the laboratory (pad 86's room)
#  u: third holds the decoder and uses it on door tag 38  x: third dies with it, respawns  U: uses it again  6: third meets 006  m: mines on the tanks (guest and host), detonated
#  r: room lists, status, places  e: guest leaves by pad 309 ('H' host / 'T' third), scene, debrief
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
import l4
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g, c = P.h, P.g, P.c
PH = sys.argv[5] if len(sys.argv) > 5 else 'iDluxU6mre'
STAGE = 34; DOAK = 0x4F; DEC = 38
l4.AVOID.update((309, 310, 135, 134))   # the two exits
wait_fp(P); settle(P); T = tagged(P, 46)
def doak(x): return find_body(x, 0x23) and [q for q in chrs(x, 0x23) if ailist_of(x, q[1])[0] in (0x425, 0x410)] or []
def carried(note): say(note, 'decoder prop %08X' % T[0][4], [(NAME[i], hand(x, i), inv(x, i)) for x, i in P.xi()])
if 'i' in PH:
    say('living', [alive_chrs(x) for x in P.xs], 'inv', [inv(x, i) for x, i in P.xi()], 'ammo', [ammo(x, i)[:10] for x, i in P.xi()])
    for t in sorted(T): print('   tag', t, 'type', T[t][1], 'model', T[t][2], 'pad', T[t][3], T[t][5], 'prop %08X' % T[t][4])
    where(P, 'start'); P.shot('start'); P.report('start')
if 'D' in PH:
    warp(c, 11); step(c); step(c); say('Doak called: flag 0x20000 after', wait_flag(P, 0x20000, 12), flags(P)); time.sleep(1)
    ho = chr_by_num(h, DOAK); say('Doak on each PC', [chr_text(x, num=DOAK) for x in P.xs])
    if ho:
        q = ho[2]; base = c.u32(PADS); room = lambda k: c.u8(c.u32(base + 44 * k + 40) + 3)
        spawn = min(range(238, 245), key=lambda k: math.dist(pad_pos(c, k), q)); same = [k for k in near_pads(c, q, 60, 1500, dy=200, n=60) if room(k) == room(spawn)] or near_pads(c, q, 60, 900, dy=200, n=5)
        say('Doak at pad %d (room %d), going in from pad %s' % (spawn, room(spawn), same[:4]))
        for pad in same[:4]:
            warp(c, pad, face=(q[0], q[2])); walk_to(c, 2, q[0], q[2], near=110, steps=16); q = chr_by_num(h, DOAK)[2]; snap(c, 2, q[0], q[1] + 20, q[2]); say('third is %.0f from Doak' % d2(bpos(c, 2), q))
            if wait_flag(P, 0x200, 20) is not None: break
    time.sleep(1.5); carried('after Doak'); say([(NAME[i], P.log_lines(f, 'gives object', 1) or P.log_lines(f, 'gift', 1)) for i, f in enumerate(P.folders())]); P.shot('doak'); P.report('Doak')
if 'l' in PH:
    warp(g, 84); step(g); P.report('laboratory (guest)')
def use(note):
    d = T[38]; q = d[5]; say(note, 'door 38', q, door_text(P, d[0]))
    ok = hold(c, 2, DEC, 'B') or hold(c, 2, DEC, 'Y'); say('decoder in hand', ok, hand(c, 2))
    for pad in near_pads(c, q, 60, 700, dy=250, n=5):
        warp(c, pad, face=(q[0], q[2])); walk_to(c, 2, q[0], q[2], near=130, steps=12); snap(c, 2, q[0], bpos(c, 2)[1] - 10, q[2]); P.shot('dec_aim')
        c.send('FIRE=1'); t = time.time(); op = None
        while time.time() - t < 8 and op is None:
            v = [x.f32(d[0] + 0xB4) for x in P.xs]
            if min(v) > 0.05: op = time.time() - t
            time.sleep(0.05)
        say('used from pad', pad, 'dist %.0f' % d2(bpos(c, 2), q), 'hand', hand(c, 2), 'door open on every PC after', op, [round(x.f32(d[0] + 0xB4), 2) for x in P.xs], [(x.u8(d[0] + 2)) for x in P.xs]); P.shot('dec_used')
        if op: return True
    return False
if 'u' in PH: say('DECODER WORKS:', use('first use')); P.report('decoder')
if 'x' in PH: die(P, 2); carried('after the death'); P.shot('respawned'); P.report('third respawned')
if 'U' in PH:
    d = T[38]; t = time.time()
    while time.time() - t < 25 and max(x.f32(d[0] + 0xB4) for x in P.xs) > 0.02: time.sleep(0.3)
    say('door shut again after %.0f s' % (time.time() - t), door_text(P, d[0])); say('DECODER WORKS AFTER THE DEATH:', use('second use'))
if '6' in PH:
    A = (8698, -423, -3194); warp(c, 125, face=(A[0], A[2])); say('006: flag 0x100 after', wait_flag(P, 0x100, 45), flags(P)); P.shot('006'); P.report('006')
if 'm' in PH:
    tk = [t for t in range(1, 11) if t in T]
    for t, who in ((2, 1), (6, 1), (10, 1), (4, 0), (8, 0), (1, 1), (5, 0)):
        x = P.xs[who]; q = T[t][5]
        if destroyed(h, T[t][0]): continue
        say('mine for tank', t, 'by', NAME[who], mine_obj(P, who, (q[0], q[1] + 40, q[2]), near_pads(x, q, 120, 600, dy=250, n=3), near=230, name='tank %d' % t, prop=T[t][4]))
    P.shot('mines'); warp(g, 118); warp(h, 119); time.sleep(0.5)
    for x, who in ((g, 1), (h, 0)):
        say(NAME[who], 'detonator', hold(x, who, 30, 'Y')); x.send('FIRE=1'); time.sleep(4)
        say('tanks gone', [sum(destroyed(y, T[t][0]) for t in tk) for y in P.xs])
    for t in tk:
        if not destroyed(h, T[t][0]): revive(P); hold(g, 1, 5, 'Y'); say('tank', t, 'shot', shoot_obj(P, 1, T[t][0], (T[t][5][0], T[t][5][1] + 40, T[t][5][2]), near_pads(g, T[t][5], 200, 700, dy=250, n=3), name='tank %d' % t))
    say('tanks gone', [sum(destroyed(y, T[t][0]) for t in tk) for y in P.xs]); P.shot('tanks'); P.report('tanks')
if 'r' in PH: revive(P); together(P); compare(P, 'before the exit')
if 'e' in PH:
    who = 0 if 'H' in PH else 2 if 'T' in PH else 1; x = P.xs[who]; revive(P)
    for y, i in P.xi(): hold(y, i, 5, 'Y')
    scene_watch(P, STAGE); q = pad_pos(x, 309); say(NAME[who], 'leaves', flags(P)); say('civilians', [[y.u32(0x82F1FAB0 + 112 * i + 0x6C) for i in range(P.n)] for y in P.xs])
    warp(x, 310, face=(q[0], q[2])); 
    if h.u32(MATCH) < 8 and not any(y.u32(CAM) == 7 for y in P.xs): together(P, secs=5); walk_to(x, who, q[0], q[2], near=30, steps=24, done=lambda: any(y.u32(CAM) == 7 or y.u32(MATCH) >= 8 for y in P.xs))
    if not wait_scene(P, 5): warp(x, 309); step(x); say('SHORTCUT: warped onto pad 309')
    say('END', ending(P, 60)); P.report('after')
logs_check(P); say('crashed', crashed(P))
