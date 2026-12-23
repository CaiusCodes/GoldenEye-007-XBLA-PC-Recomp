# egyptian.py <T> <M> <R> <tag> [phases]: Egyptian (stage 32) on 00 Agent in co-op, start to end.
# NET_STAGE=32 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
#  i start state   w host treads on a trap tile   r the puzzle resets when he leaves
#  p the safe path (solver: guest, with H the host; W: the other Bond waits in the room of pad 69 meanwhile)
#  g the solver takes the gun and bullets   d guest dies, comes back with them   b Baron three times   e ending, debrief
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
PH = sys.argv[5] if len(sys.argv) > 5 else 'iwrpgdbe'
S = 0 if 'H' in PH else 1   # who solves the puzzle
O = 1 - S
wait_fp(P); settle(P)
tags = tagged(P, 30)
DOORS = (0, 1, 2, 3)
def doors(n): say(n, *['| door %d %.2f/%.2f' % (t, h.f32(tags[t][0] + 0xB4), g.f32(tags[t][0] + 0xB4)) for t in DOORS])
def gunflags(): return ['tag %d host %08X guest %08X' % (t, h.u32(tags[t][0] + 8), g.u32(tags[t][0] + 8)) for t in (4, 5)]
# trap pads 151..174; this way keeps 187 from all of them; the last tile = pad 166
PATH = [(1101, 2214), (1281, 2214), (1468, 2214), (1468, 2402), (1468, 2597), (1468, 2765), (1652, 2765), (1828, 2765), (1828, 2597),
        (2019, 2597), (2019, 2402), (2199, 2402), (2394, 2402), (2394, 2601)]
def drones(x): return [(p, [round(v) for v in pos]) for p, t, o, ot, pos in props(x, (13,))]
if 'i' in PH:
    say('alive', alive_chrs(h), alive_chrs(g), inv(h, 0), inv(g, 1)); doors('start'); P.report('start'); P.shot('start')
    say('Baron host', [c for c in chrlist(h) if c[1] == 12], 'guest', [c for c in chrlist(g) if c[1] == 12])
    say('drone guns', len(drones(h)), len(drones(g)), drones(h)[:6])
if 'w' in PH:
    warp(h, 145, face=(1281, 2597)); say('host in the hall', [round(v) for v in bpos(h, 0)]); P.shot('hall')
    warp(h, 152); step(h, 5); time.sleep(1.0); doors('host on trap tile 152 +2 s'); time.sleep(4); doors('+6 s'); P.shot('trap'); say(gunflags())
    coop_log('script:', 6)
if 'r' in PH:
    warp(h, 69); step(h); time.sleep(3); doors('host at pad 69: %s' % [round(v) for v in bpos(h, 0)]); say(flags(P))
    warp(h, 149); step(h); time.sleep(3); doors('host back at the start')
if 'p' in PH:
    x = X[S]
    if 'W' in PH: warp(X[O], 69); step(X[O]); say(NAME[O], 'waits at pad 69', [round(v) for v in bpos(X[O], O)])
    warp(x, 145, face=(1101, 2214)); time.sleep(0.5); say(NAME[S], 'at', [round(v) for v in bpos(x, S)]); doors('solver in the room')
    go(S, [(20, 2589)], near=20, secs=5); snap(x, S, 300, bpos(x, S)[1], 2589); x.send('A'); time.sleep(2.5); doors('door 2 used by the ' + NAME[S])
    ok = go(S, [(700, 2589), (1070, 2560)] + PATH, near=25, secs=60, quiet=False); say('path walked', ok); doors('last tile')
    if not ok: P.shot('stuck'); sys.exit()
    P.shot('case0')
    for k in range(10):
        time.sleep(1); doors('last tile +%d s' % (k + 1)); print('    ', gunflags(), flush=True)
    P.shot('case')
if 'g' in PH:
    x = X[S]
    P.shot('case4')   # the case's stand is in the way from the front: round its two ends
    for t, way in ((4, [(2400, 2450), (2600, 2450), (2590, 2480)]), (5, [(2600, 2450), (2400, 2450), (2400, 2700), (2600, 2700), (2595, 2680)])):
        go(S, way, near=25, secs=12); time.sleep(0.7)
        say(NAME[S], [round(v) for v in bpos(x, S)], inv(x, S), 'ammo', ammo(x, S)[:14]); doors('at the gun'); print('    ', gunflags(), flush=True)
    P.report('golden gun'); say('tags on host/guest', ['%d %02X/%02X' % (t, h.u8(tags[t][0] + 2), g.u8(tags[t][0] + 2)) for t in (4, 5)],
                               'loose there: host', [r[2:5] for r in pickups(h) if d2(r[4], tags[4][5]) < 300], 'guest', [r[2:5] for r in pickups(g) if d2(r[4], tags[4][5]) < 300])
    say('gun in hand', hold(x, S, 19, 'Y')); P.shot('gun')
if 'd' in PH:
    x = X[S]; say(NAME[S], 'before', inv(x, S), ammo(x, S)[:14]); die(S); say(NAME[S], 'after', inv(x, S), ammo(x, S)[:14], '| teammate', inv(X[O], O))
    say('golden guns lying about: host', [r for r in pickups(h) if r[3] == 19], 'guest', [r for r in pickups(g) if r[3] == 19]); P.shot('respawned'); P.report('after the death')
def baron(n, who):
    until(lambda: chr_by_num(h, n), 40, 'Baron %X there' % n); c = chr_by_num(h, n)
    if not c: say('NO BARON', chrlist(h)); return False
    say('Baron %X' % n, chr_text(h, num=n), '| guest', chr_text(g, num=n)); say('chrs of body 12 on the guest', [c for c in chrlist(g) if c[1] == 12])
    # nobody touches him for 8 s: no flag may come by itself
    f0 = F(), F(g); T = time.time()
    while time.time() - T < 8:
        f = F(), F(g)
        if f != f0: say('   flags while he lives %08X %08X -> %08X %08X' % (*f0, *f), 'after %.1f s' % (time.time() - T)); f0 = f
        time.sleep(0.1)
    x = X[who]; q = chr_by_num(x, n)
    pads = near_pads(x, q[2], 250, 1200, dy=300, n=8); say('pads', pads)
    warp(x, pads[0], face=(q[2][0], q[2][2])); snap(x, who, *q[2]); P.shot('baron%X' % n)
    return True
def shoot_baron(n, who, gun, secs=120):
    """Real shots with this gun until he is gone on the host."""
    x = X[who]; say(NAME[who], 'holds', gun, hold(x, who, gun, 'Y')); T = time.time(); k = 0; shots = 0
    while time.time() - T < secs and not is_dead(h, n):
        c = chr_by_num(x, n)
        if not c: break
        if d2(c[2], bpos(x, who)) > 1500 or k >= 4:
            pads = near_pads(x, c[2], 250, 1200, dy=300, n=10); warp(x, pads[(shots // 4) % len(pads)], face=(c[2][0], c[2][2])); k = 0
        if shoot_chr(P, who, c, shots=1, need_view=True): shots += 1; time.sleep(0.8 if gun == 19 else 0.1)
        k += 1
    say('Baron %X' % n, 'dead' if is_dead(h, n) else 'ALIVE', 'after %.0f s, %d shots by %s' % (time.time() - T, shots, NAME[who]), chr_text(h, num=n), '| guest', chr_text(g, num=n), flags(P))
if 'b' in PH:
    for n, who, gun in ((0x14, S, 19), (0x15, S, 19), (0x16, S, 19))[1 if '2' in PH else 0:]:   # '2': go on from the second one
        if n == 0x16 and 'x' in PH: lie_down(1 - who)   # x: the other Bond lies dead when the last objective is done
        if not baron(n, who): break
        shoot_baron(n, who, gun)
        P.shot('dead%X' % n)
        until(lambda: not chr_by_num(h, n), 25, 'Baron %X gone' % n); time.sleep(1); P.report('Baron %X' % n)
        say('chrs of body 12: host', [c for c in chrlist(h) if c[1] == 12], 'guest', [c for c in chrlist(g) if c[1] == 12])
if 'e' in PH:
    say('END', ending(P, 120, shots=(2, 6, 12, 18, 22, 25, 28, 30, 32, 34, 36, 38, 40, 44))); P.report('after')
say('crashed', crashed(P))
