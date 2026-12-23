# Frigate (stage 26) start to end: frigate.py <tools> <M> <R> <tag> [attach] [steps...]   step=guest|host picks the player
# steps (default all): bomb1 (with hostage 44) hostages bomb2=host die tracker rooms exit; DIFF=0: two hostages are enough
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; R, tag = sys.argv[3], sys.argv[4]
steps = sys.argv[5:] or 'bomb1 hostages check bomb2=host bothdie tracker rooms exit'.split()
if 'attach' in steps:
    for x in (h, g): x.send('FARM')
    time.sleep(.6); g.send('CVAR=ge_coop_test_list_tags=100'); time.sleep(1.8)
else:
    boot(P); compare(P, 'start')
N = {h: Nav(h), g: Nav(g)}
W = lambda who: (g, 1, 'COOPB') if who == 'guest' else (h, 0, 'COOPA')
NP = 178
PADS = [(k, pad_pos(h, k)) for k in range(NP)]
HOST = (44, 45, 48, 49, 52, 53)


def objs():
    l = grep(P, 'COOPA', 'objectives: status', 1); return l[-1].split('status ')[1][:5] if l else '00000'


def fl(): return ['%X' % f for f in flags(P)] if isinstance(flags(P), (tuple, list)) else flags(P)


def near_pad(q, lo=0, hi=9999, skip=()):
    c = [(d2(q, p) + 3 * abs(p[1] - q[1] + 60), k) for k, p in PADS if p and any(p) and k not in skip and lo <= d2(q, p) <= hi and abs(p[1] - q[1]) < 160]
    return min(c)[1] if c else None


def step_look():
    print('host', inv(P, 'COOPA')[0], '| guest', inv(P, 'COOPB')[1])
    for t in range(6):
        o = P.tag_obj(t)
        if o:
            p = h.u32(o + 16); print('tag', t, 'type', h.u8(o + 3), 'model', h.u32(o + 4) >> 16, [round(h.f32(p + 12 + 4 * k)) for k in range(3)] if p else None, end='; ')
    print(); print('chrs', [(h.u32(c[1]) >> 16, h.u8(c[1] + 15), [round(v) for v in c[2]]) for c in chrs(h) if h.u8(c[1] + 15) != 17])


def step_hostages(who='guest', which=HOST, wait=True):
    for hn in which:
        c = chr_num(h, hn)
        if not c: print('   hostage %d gone already' % hn); continue
        x, i, _ = W('host' if hn == 53 and who == 'guest' else who); quiet(i); hold(x, i, 11, 'Y')
        cn = {44: 1, 45: 9, 48: 15, 49: 22, 52: 20, 53: 28}[hn]; captor = chr_num(h, cn)
        if not captor or captor[3] in (4, 5): print('   captor %d of hostage %d is dead already; hostage act %d' % (cn, hn, c[3])); continue
        ok = False; used = [hn]
        for t in range(3):          # another place when the first has no clear line
            k = {9: 46, 15: 16, 22: 119, 20: 21, 28: 54, 1: 2}[cn] if t == 0 else near_pad(captor[2], 150, 500, skip=used) or near_pad(captor[2]); used.append(k); warp(x, k); time.sleep(.3); t0 = time.time(); shots = 0
            while time.time() - t0 < 3.5:
                q = chr_num(x, cn)
                if not q or q[3] in (4, 5): ok = True; break
                by = bondpos(x, i)[1]; head = by - 6 if abs(by - q[2][1]) < 90 else q[2][1] + 60
                face(x, i, (q[2][0], head - 45 * (shots % 2), q[2][2]), tol=1.0); x.send('FIRE=1'); shots += 1; time.sleep(.25)
            print('   captor %d shot at from pad %d, %d away, %d shots, %.1f s' % (cn, k, d2(captor[2], bondpos(x, i)), shots, time.time() - t0))
            hc = chr_num(x, hn)
            if ok or not hc or hc[3] in (4, 5): break
        if not ok: x.send('CVAR=ge_coop_test_hit=2'); time.sleep(2.5)
        time.sleep(1.5); c2 = chr_num(h, hn); cc = chr_num(h, cn)
        print('   hostage %d %s, captor %d %s (killed by the %s, real shots %s): hostage act %s at %s, flags %s, status %s' % (hn, [round(v) for v in c[2]], cn, 'down' if not cc or cc[3] in (4, 5) else 'alive', 'guest' if i else 'host', ok, c2 and c2[3], c2 and [round(v) for v in c2[2]], fl(), objs()))
    for _ in range(40 if wait else 0):
        if objs()[0] != '0': break
        time.sleep(1)
    P.report('hostages'); P.shot('hostages'); h.send('CVAR=ge_coop_test_target=-1')
    print('   hostages left host', [(n, chr_num(h, n)[3]) for n in HOST if chr_num(h, n)], 'guest', [(n, chr_num(g, n)[3]) for n in HOST if chr_num(g, n)])


def quiet(i):
    """test shortcut: the guards aim at the other player's Bond (far away), not at player i"""
    h.send('CVAR=ge_coop_test_target=%d' % (1 - i)); time.sleep(.3)


def clear(x, i, r=900, most=12):
    """test hits on the guards round this Bond, never while a hostage is the nearest"""
    for _ in range(most):
        nb = sorted((d2(q[2], bondpos(x, i)) + 3 * abs(q[2][1] - bondpos(x, i)[1]), x.u32(q[1]) >> 16) for q in chrs(x) if q[3] not in (4, 5))
        if not nb or nb[0][0] > r or nb[0][1] in HOST: break
        x.send('CVAR=ge_coop_test_hit=1'); time.sleep(1.1)


def bomb(t, who):
    x, i, folder = W(who); o = P.tag_obj(t); p = x.u32(o + 16); pos = [x.f32(p + 12 + 4 * k) for k in range(3)]
    quiet(i)
    if t == 1:
        step_hostages(who, (44,), wait=False); quiet(i)
        for k in (1, 2, 60):        # the captor is dead: his place is free; the freed hostage may stand in one of the ways
            warp(x, k); time.sleep(.5); N[x].go(x, i, (pos[0], pos[1] - 60, pos[2]), near=80, secs=8, open_doors=False); x.send('FARM')
            if d2(bondpos(x, i), pos) < 110: break
    else:
        warp(x, 115); time.sleep(.4); clear(x, i); N[x].go(x, i, (310, 100, -4615), near=30, secs=20, open_doors=False); clear(x, i)
    x.send('FARM'); print('   bomb', t, [round(v) for v in pos], 'Bond', [round(v) for v in bondpos(x, i)], 'destroyed already', destroyed(h, o), inv(P, folder)[i])
    for _ in range(3):
        hold(x, i, 39, 'B'); time.sleep(1.7); face(x, i, pos, tol=1.5); print('   holds', held(x, i)); P.shot('bomb%d' % t)
        x.send('FIRE=1'); time.sleep(1.8)          # the gadget's use; A would set it off
        if objs()[t] != '0': break
    P.report('bomb %d defused by the %s' % (t, who)); h.send('CVAR=ge_coop_test_target=-1')
    print('   text host', grep(P, 'COOPA', 'script line', 1)[-1:], 'bomb destroyed host %s guest %s' % (destroyed(h, o), destroyed(g, o)))


def step_bomb1(who='guest'): bomb(1, who)
def step_bomb2(who='host'): bomb(2, who)


def step_tracker(who='guest'):
    x, i, folder = W(who); o = P.tag_obj(0); p = x.u32(o + 16); pos = [x.f32(p + 12 + 4 * k) for k in range(3)]
    k = near_pad((pos[0], pos[1] - 60, pos[2]), 100, 700) or near_pad(pos); warp(x, k); time.sleep(.5)
    N[x].go(x, i, (pos[0], pos[1] - 90, pos[2] + 260), near=60, secs=12); x.send('FARM')
    hold(x, i, 47, 'B'); time.sleep(1.7); face(x, i, (pos[0], pos[1] + 30, pos[2]), tol=1.5); P.shot('tracker'); print('   heli', [round(v) for v in pos], 'Bond', [round(v) for v in bondpos(x, i)], 'holds', held(x, i), inv(P, folder)[i])
    x.send('FIRE=1'); time.sleep(3.5); P.report('tracker by the %s' % who); print('   ', inv(P, folder)[i], 'flags', fl())
    for nm, y in (('host', h), ('guest', g)): print('    thrown on the', nm, [(q[3], q[4], [round(c) for c in q[5]]) for q in props(y) if q[3] in (8, 10) and d2(q[5], pos) < 900])


def lines(pat, n=8):
    for c in ('COOPA', 'COOPB'):
        for l in grep(P, c, pat, n): print('    ', c, l[12:24], l.split('GECOOP')[-1][:150])


def step_die(who='guest'):
    """guest: the host stands in the engine room, where no pad is open, so the guest comes back at the start point (the exit's room).
    host: the guest stands on the bridge"""
    x, i, f = W(who); y, j, _ = W('host' if who == 'guest' else 'guest'); y.send('FARM'); before = inv(P, f)[i]
    if who == 'guest': warp(y, 115); time.sleep(.5); N[y].go(y, j, (310, 100, -4615), near=30, secs=20, open_doors=False); y.send('FARM')
    else: warp(y, 4)
    x.send('FARM'); warp(x, 46); time.sleep(5); print('   before:', before, 'dies at', [round(v) for v in bondpos(x, i)], 'the other at', [round(v) for v in bondpos(y, j)])
    die_and_respawn(P, i, who); time.sleep(20)          # longer than the 15 s rule
    print('   20 s later: match', state(P), 'at', [round(v) for v in bondpos(x, i)]); lines('respawns |back in room|counts for room|mission over')


def step_bothdie():
    """both down at the same time: nobody to come back beside, so the start point = the exit's room"""
    b0, b1 = inv(P, 'COOPA')[0], inv(P, 'COOPB')[1]
    for x in (h, g): x.send('FARM')
    warp(h, 4); warp(g, 46); time.sleep(5); print('   before:', b0, '|', b1)
    for x in (h, g): x.send('CVAR=ge_coop_test_god=false')
    time.sleep(.5); h.send('HARM=2'); g.send('HARM=2'); time.sleep(3.5)
    print('   down: host %s guest %s' % (h.u32(player(h, 0) + 480), g.u32(player(g, 1) + 480)))
    for x, i, n in ((g, 1, 'guest'), (h, 0, 'host')):
        for _ in range(15):
            if x.u32(player(x, i) + 480) == 0: break
            x.send('START'); time.sleep(1.2)
        x.send('CVAR=ge_coop_test_god=true'); time.sleep(1); print('   %s up at %s (start pad 0x99 room: about [-974, -140, 282])' % (n, [round(v) for v in bondpos(x, i)]))
    time.sleep(20); print('   20 s later:', state(P), 'host at', [round(v) for v in bondpos(h, 0)], 'guest at', [round(v) for v in bondpos(g, 1)])
    print('   after:', inv(P, 'COOPA')[0], '|', inv(P, 'COOPB')[1]); lines('respawns |back in room|counts for room|mission over')


def step_check():
    """00 Agent: stop here when the hostages are lost already"""
    for t in range(2):          # hostages still held by a living captor get another go
        if objs()[0] in '12': break
        left = [n for n, c in {44: 1, 45: 9, 48: 15, 49: 22, 52: 20, 53: 28}.items() if chr_num(h, n) and chr_num(h, n)[3] not in (4, 5) and chr_num(h, c) and chr_num(h, c)[3] not in (4, 5)]
        print('   still held:', left)
        if left: step_hostages('guest', left, wait=False)
        for _ in range(75):     # the freed ones count when they have reached their pads
            if objs()[0] in '12': break
            time.sleep(1)
    if objs()[0] != '1' or objs()[1] != '1': print('CHECK FAILED status', objs()); sys.exit(3)
    print('CHECK OK status', objs())


def step_rooms():
    import subprocess; print(subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True).stdout.strip())


def step_exit(who='guest'):
    """back into the boat on foot, no button once the closing scene has begun"""
    x, i, _ = W(who); compare(P, 'before the exit'); q = pad_pos(x, 0x99); w = pad_pos(x, 0x95)
    k = near_pad(q, 150, 1500, skip=(0x99, 0x95)); print('   exit pad', [round(v) for v in q], 'pad 0x95', [round(v) for v in w], 'from pad', k)
    warp(x, k); time.sleep(1); e = time.time() + 12
    while time.time() < e and d2(bondpos(h, i), bondpos(g, i)) > 60: time.sleep(.2)
    print('   at', [round(v) for v in bondpos(x, i)], 'camera', x.u32(CAM)); 
    try: N[x].go(x, i, (q[0], q[1], q[2]), near=30, secs=30, stop=lambda: x.u32(CAM) == 7)
    except TypeError: print('   the match ended on the way')        # a failed mission has no closing scene
    x.send('FARM'); 
    try: print('   at', [round(v) for v in bondpos(x, i)])
    except TypeError: pass
    finish(P, R, tag, press=0); lines('back in room|counts for room|closing scene|mission over|debrief: mission')


for s in steps:
    if s == 'attach': continue
    f, _, who = s.partition('=')
    print('=== ' + s); globals()['step_' + f](*([who] if who else []))
    if not (h.alive() and g.alive()): print('A COPY IS GONE host %s guest %s' % (h.alive(), g.alive())); break
print('statistics'); stats(P)
