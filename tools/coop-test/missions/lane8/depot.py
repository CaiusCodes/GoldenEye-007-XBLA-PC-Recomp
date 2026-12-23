# depot.py <T> <M> <R> <tag> [phases]: Depot (stage 30) on 00 Agent in co-op, start to end.
# NET_STAGE=30 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
#  i start state, tags, locked doors   c the crates (tags 10-26) shot by the guest   m computers: host tag 2, guest tags 3 and 1   k safe key (tag 0) by the guest
#  s safe door opened by the guest, blueprint (tag 5) taken by the guest   d guest dies and comes back   g the train's guards 14 and 15 looked at
#  e the guest opens the train door (tag 6) and goes in: ending, debrief   E the host does it   F as e, but with objectives missing (mission failed)
#  w with e/E: wait until both PCs have the leaving Bond in one place, and log both door halves through the scene
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
PH = sys.argv[5] if len(sys.argv) > 5 else 'icmksde'
wait_fp(P); settle(P)
tags = tagged(P, 30)
CRATES = [t for t in range(10, 27) if t in tags]
def doors(n): say(n, *['| door %d %.2f/%.2f' % (t, h.f32(tags[t][0] + 0xB4), g.f32(tags[t][0] + 0xB4)) for t in (6, 7)], flags(P))
def burst(name, n=4, gap=0.4):
    for k in range(n): P.shot('%s%d' % (name, k)); time.sleep(gap)
def gun(who, want=(4, 15, 8, 10, 13)):
    x = X[who]
    if hand(x, who) not in want:
        for w in want:
            if hold(x, who, w, 'Y'): break
    if hand(x, who) in (4, 5, 7, 10) and ammo(x, who)[1] < 60: give_ammo(who, 1, 200); say('SHORTCUT: 200 9 mm rounds into the', NAME[who], 'pocket')
    if hand(x, who) in (8, 13) and ammo(x, who)[3] < 60: give_ammo(who, 3, 200); say('SHORTCUT: 200 rifle rounds into the', NAME[who], 'pocket')
def shoot(who, t, rmax=600, rmin=60, dy=250, n=6, lift=0):
    o, q = tags[t][0], tags[t][5]
    if destroyed(h, o): say('tag', t, 'destroyed already on host/guest', destroyed(h, o), destroyed(g, o)); return True
    gun(who); r = shoot_obj(P, who, o, (q[0], q[1] + lift, q[2]), near_pads(X[who], q, rmin, rmax, dy=dy, n=n), name='%s: tag %d' % (NAME[who], t), shots=4)
    say('tag', t, 'by the', NAME[who], 'destroyed host/guest', r); return r[0]
def take(who, t, note):
    """Walk to a tagged object and press A until it is in the pocket. Pictures of its text."""
    x, q = X[who], tags[t][5]; prop = 'p%08X' % tags[t][4]
    for pad in ((262, 261) if t == 5 else near_pads(x, q, 0, 500, dy=250, n=5)):   # tag 5: not its own pad, that is inside the safe
        up('before %s' % note); warp(x, pad, face=(q[0], q[2])); go(who, [(q[0], q[2])], near=70 if t == 5 else 45, secs=3, done=lambda: prop in inv(x, who))
        if prop in inv(x, who): burst(note + '_now', 10 if t == 0 else 5, 0.15)   # the text comes at once
        else: snap(x, who, *q, rounds=3)
        if prop not in inv(x, who): x.send('A'); time.sleep(0.3)
        burst(note, 3, 0.3)
        say(note, NAME[who], 'at', [round(v) for v in bpos(x, who)], 'dist %.0f' % d2(bpos(x, who), q), inv(x, who), 'in the world host/guest', *[any(r[0] == tags[t][4] for r in props(z)) for z in X])
        if prop in inv(x, who): return True
    return False
if 'i' in PH:
    say('Bonds', inv(h, 0), inv(g, 1), 'alive', alive_chrs(h), alive_chrs(g)); doors('start'); P.report('start'); P.shot('start')
    for t in sorted(tags): print('  tag', t, 'type %d model %d pad %d prop %08X' % (tags[t][1], tags[t][2], tags[t][3], tags[t][4]), tags[t][5], 'flags %08X' % h.u32(tags[t][0] + 8), 'pads near', near_pads(h, tags[t][5], 30, 500, dy=250, n=6))
    print('  pads', {p: [round(v) for v in pad_pos(h, p)] for p in (46, 47, 50, 271, 272, 273, 274, 275, 276, 277, 278, 280, 281, 282, 283, 284, 291, 341, 10048, 10049)})
    for p, t, o, ot, pos in props(h, (1,)):
        if h.u32(o + 0x9C): print('  locked door obj %08X at %s lock %X flags %08X %08X' % (o, [round(v) for v in pos], h.u32(o + 0x9C), h.u32(o + 8), h.u32(o + 12)), 'pads', near_pads(h, pos, 40, 400, dy=200, n=6))
    for n in (14, 15): say('train guard', n, chr_text(h, num=n))
if 'c' in PH:
    for t in CRATES: up('at the crates'); shoot(1, t, lift=30)
    say('crates left: host', [t for t in CRATES if not destroyed(h, tags[t][0])], 'guest', [t for t in CRATES if not destroyed(g, tags[t][0])]); P.shot('crates'); P.report('crates')
if 'm' in PH:
    up('at the computers'); shoot(0, 2, lift=20); up(); shoot(1, 3, lift=20); up(); shoot(1, 1, lift=0); P.shot('computers'); P.report('computers')
if 'k' in PH: say('safe key', take(1, 0, 'key')); P.report('safe key')
SAFE = [(o, pos) for p, t, o, ot, pos in props(h, (1,)) if h.u32(o + 0x9C) & 2]
if 's' in PH and SAFE:
    o, pos = SAFE[0]
    for pad in (262, 261):   # the upper floor
        up('at the safe'); warp(g, pad, face=(pos[0], pos[2])); go(1, [(pos[0], pos[2])], near=90, secs=3); snap(g, 1, *pos, rounds=3); P.shot('safe'); g.send('A'); time.sleep(2.5)
        say('safe door by the guest from', [round(v) for v in bpos(g, 1)], 'open host/guest %.2f/%.2f' % (h.f32(o + 0xB4), g.f32(o + 0xB4)))
        if h.f32(o + 0xB4) > 0.3: break
    P.shot('safeopen'); say('blueprint', take(1, 5, 'blueprint')); P.report('safe')
if 'd' in PH:
    say('guest before', inv(g, 1)); die(1); say('guest after', inv(g, 1)); P.report('after the death')
if 'g' in PH:
    for n in (14, 15): say('train guard', n, 'host', chr_text(h, num=n), '| guest', chr_text(g, num=n))
def apart(who): return max(abs(a - b) for a, b in zip(bpos(h, who), bpos(g, who)))
def together(who, note, secs=20):
    """After a warp the other PC's copy glides after the Bond: wait until both PCs have him within 60, for half a second."""
    t0, ok = time.time(), 0; first = apart(who)
    while time.time() - t0 < secs and ok < 5: ok = ok + 1 if apart(who) < 60 else 0; time.sleep(0.1)
    say(note, 'copies of the', NAME[who], 'apart %.0f at first, %.0f after %.1f s' % (first, apart(who), time.time() - t0), 'TOGETHER' if ok >= 5 else 'NOT TOGETHER')
def watch(who, out, stop):
    """Doors 6 and 7 on both PCs (open, state 0 still 1 opening 2 closing, speed), one line per change, until the level is left."""
    t0, last = time.time(), None
    while not stop and h.stage() == 30 and g.stage() == 30:
        try:
            r = [(z.f32(tags[t][0] + 0xB4), z.u8(tags[t][0] + 0xBC), z.f32(tags[t][0] + 0xB8)) for z in X for t in (6, 7)]; c = (h.u32(CAM), g.u32(CAM)); d = apart(who)
        except Exception as e: out.append('   watch: %r' % e); break
        k = [q[1] for q in r] + list(c)
        if last is None or k != last[1] or max(abs(q[0] - l) for q, l in zip(r, last[0])) > 0.09:
            last = ([q[0] for q in r], k)
            out.append('   %6.2f host 6 %.2f/%d/%+.3f 7 %.2f/%d/%+.3f | guest 6 %.2f/%d/%+.3f 7 %.2f/%d/%+.3f | cam %d/%d | apart %.0f' % ((time.time() - t0,) + sum(r, ()) + c + (d,)))
        time.sleep(0.03)
for who in ([1] if 'e' in PH or 'F' in PH else []) + ([0] if 'E' in PH else []):
    x = X[who]; up('before the train'); q = tags[6][5]; doors('before the train')
    for pad in (270, 268, 269):   # outside the train; the nearer pads are inside it, in the exit room
        warp(x, pad, face=(q[0], q[2])); go(who, [(q[0], q[2])], near=110, secs=4); snap(x, who, *q, rounds=3)
        if 'w' in PH: together(who, 'at the train door:')
        P.shot('train'); x.send('A'); time.sleep(2.0); doors('A at the train door by the %s from pad %d' % (NAME[who], pad))
        if h.f32(tags[6][0] + 0xB4) > 0.3: break
    P.report('train door'); t = pad_pos(x, 271); say('exit pad 271', t)
    lines, stop = [], []
    if 'w' in PH:
        import threading
        together(who, 'before he steps in:'); W = threading.Thread(target=watch, args=(who, lines, stop)); W.start()
    go(who, [(q[0], q[2]), (t[0], t[2])], near=60, secs=12, done=lambda: h.u32(CAM) != 4)
    say(NAME[who], 'at', [round(v) for v in bpos(x, who)], 'cam', h.u32(CAM), g.u32(CAM))
    say('END', ending(P, 90, shots=(1, 2.5, 4, 5.5, 7, 8.5, 10, 11.5, 13, 14.5, 16, 18, 20, 23, 26)))
    if 'w' in PH: stop.append(1); W.join(5); print('\n'.join(lines))
    P.report('after')
say('crashed', crashed(P))
