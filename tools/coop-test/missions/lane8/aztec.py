# aztec.py <T> <M> <R> <tag> [phases]: Aztec (stage 28) on 00 Agent in co-op, start to end.
# NET_STAGE=28 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=2 --ge_coop_skip_intro=true --ge_coop_test_god=true
#  i start state   j Jaws (chr 42) shot by the guest, who takes his key card   t the DAT tape (tag 12) by the guest
#  m floppy (item 50) on the guidance mainframe (tag 19) by the guest   c hall console (tag 11: exhaust bay) by the guest   C ... again by the host
#  d guest dies and comes back with its items   l DAT (item 73) on the launch computer (tag 15) by the guest   e countdown, ending, debrief
import sys
sys.path.insert(0, sys.argv[3])
from lib8 import *
PH = sys.argv[5] if len(sys.argv) > 5 else 'ijtmdcle'
wait_fp(P); settle(P)
tags = tagged(P, 30)
def fix(why=''):
    """SHORTCUTS until bugs 'gadget finds no object' and 'DAT tape not in hand' are fixed (NOFIX in the phases: leave the game alone)."""
    if 'Z' not in PH: return   # both are fixed since build bd0eb7f: only with phase Z
    for x in X:
        x.send('CVAR=ge_coop_shown_first=false')
        for i in (0, 1):
            if x.u32(player(x, i) + 4764) == 0: Poker(x).w32(player(x, i) + 4764, tags[12][0] + 0x80)
    say('SHORTCUT: ge_coop_shown_first=false, Rename list put back at player+4764', why)
DOORS = [t for t in (0, 9, 10, 13, 20) if t in tags]
def doors(n): say(n, *['| door %d %.2f/%.2f' % (t, h.f32(tags[t][0] + 0xB4), g.f32(tags[t][0] + 0xB4)) for t in DOORS], flags(P))
def texts(n=2): coop_log('prints text', n)
def use(who, tag, pads, item=None, press=('A',)):
    """Stand near a tagged object, take the item in hand, look at the object and use it: stops when a script flag changes."""
    x = X[who]; q = tags[tag][5]
    for pad in pads:
        warp(x, pad, face=(q[0], q[2]))
        if d2(bpos(x, who), q) > 150: go(who, [(q[0], q[2])], near=120, secs=4)
        if item: hold(x, who, item, 'B') or hold(x, who, item, 'Y')
        e = snap(x, who, *q)
        for b in press:
            f = F(); x.send(b); time.sleep(1.6)
            say('  ', NAME[who], 'uses tag %d from pad %d with %s, item %s, dist %.0f aim %.1f %.1f' % (tag, pad, b, W.get(hand(x, who), hand(x, who)), d2(bpos(x, who), q), *e), flags(P))
            texts(1)
            if F() != f: return True
    return False
if 'i' in PH:
    say('Bonds', inv(h, 0), inv(g, 1), 'alive', alive_chrs(h), alive_chrs(g)); doors('start'); P.report('start'); P.shot('start')
    for t in sorted(tags): print('  tag', t, 'type %d model %d pad %d prop %08X' % (tags[t][1], tags[t][2], tags[t][3], tags[t][4]), tags[t][5], 'pads near', near_pads(h, tags[t][5], 40, 400, dy=160, n=6))
    c = chr_by_num(h, 42); say('Jaws', chr_text(h, num=42), 'body', h.u8(c[1] + 15) if c else '', 'carries', children(h, c[0]) if c else '')
def burst(name, n=4, gap=0.5):
    """Pictures of both PCs right after something that prints a text."""
    for k in range(n): P.shot('%s%d' % (name, k)); time.sleep(gap)
if 'L' in PH:   # Jaws's door without his key: its own text, on the PC of the Bond who tries it
    for who in (1, 0):
        warp(X[who], 26, face=(-1440, 1)); go(who, [(-1345, 1)], near=15, secs=3); X[who].send('A'); burst('locked%s' % NAME[who], 2); say(NAME[who], 'tried door 13 without the key'); doors('locked'); warp(X[who], 130, face=(6000, 130)); time.sleep(5)
def keys(x): return [r for r in pickups(x) if r[2] == 4]
if 'j' in PH and is_dead(h, 42): say('Jaws is dead already'); PH += 'K'
if 'j' in PH and 'K' not in PH:
    say('Jaws host', chr_text(h, num=42), '| guest', chr_text(g, num=42)); print('   guest', inv(g, 1), ammo(g, 1)[:14], flush=True)
    T = time.time()
    while time.time() - T < 260 and not is_dead(h, 42):
        up('while hunting Jaws')
        c = chr_by_num(g, 42); pads = near_pads(g, c[2], 200, 900, dy=250, n=8)
        if not pads: say('no pads', c[2]); break
        warp(g, pads[int(time.time()) % len(pads)], face=(c[2][0], c[2][2]))
        for k in range(8):
            c = chr_by_num(g, 42)
            if is_dead(h, 42) or not c: break
            snap(g, 1, c[2][0], c[2][1] + 62, c[2][2], rounds=2)   # his head
            if not onscreen(g, c[0]): break
            g.send('FIRE=3'); time.sleep(0.5)
        if ammo(g, 1)[1] < 30 and hand(g, 1) in (4, 5, 10): give_ammo(1, 1, 100); say('SHORTCUT: 9 mm rounds put back')
    P.shot('jaws')
    say('Jaws after %.0f s: host' % (time.time() - T), chr_text(h, num=42), '| guest', chr_text(g, num=42)); time.sleep(4); doors('Jaws dead')
    k = keys(g); say('keys: host', [r[4] for r in keys(h)], 'guest', [r[4] for r in k])
    PH += 'K'
if 'K' in PH:
    for t in range(6):
        up("at Jaws's key"); k = keys(g)
        if not k: break
        q = k[0][4]; pads = near_pads(g, q, 0, 900, dy=300, n=6); warp(g, pads[t % len(pads)], face=(q[0], q[2])); go(1, [(q[0], q[2])], near=15, secs=6, done=lambda: len(keys(g)) < len(k))
        if len(keys(g)) < len(k): burst('key')
    say('guest', inv(g, 1), 'keys left: host', len(keys(h)), 'guest', len(keys(g))); P.report('Jaws')
def walk(who, to, near=22, secs=4):
    """Small steps to a point: for desks, where go() runs past."""
    x, T = X[who], time.time()
    while time.time() - T < secs:
        me = bpos(x, who); dx, dz = to[0] - me[0], to[1] - me[2]; d = math.hypot(dx, dz)
        if d < near: return True
        a = math.radians(yaw(x, who)); f = (-math.sin(a), math.cos(a)); r = (-math.cos(a), -math.sin(a))
        ly, lx = (dx * f[0] + dz * f[1]) / d, (dx * r[0] + dz * r[1]) / d; k = 30000 / max(abs(lx), abs(ly)); n = 10 if d > 150 else 4 if d > 60 else 2
        x.send('L=%d,%d,%d' % (lx * k, ly * k, n)); time.sleep(n / 60 + 0.22)
    say('  walk: at', [round(v) for v in bpos(x, who)], 'wanted', to); return False
def inside():
    """The guest opens Jaws's door (tag 13, his key card) from pad 26 and goes in: quickly, guards' grenades wreck the mainframe."""
    if h.f32(tags[13][0] + 0xB4) < 0.5:
        warp(g, 26, face=(-1440, 1)); go(1, [(-1345, 1)], near=15, secs=3); g.send('A')   # already aimed (yaw west, 25 degrees down) for the desks
        until(lambda: h.f32(tags[13][0] + 0xB4) > 0.6 and g.f32(tags[13][0] + 0xB4) > 0.6, 6, "door 13 (Jaws's key card) open on both")
    else: warp(g, 26, face=(-1440, 1))
up()
def around(q, r, dy=250): return [chrnum(h, c) for c in sorted(chrs(h), key=lambda c: d2(c[2], q)) if hostile(h, c, ()) and d2(c[2], q) < r and abs(c[2][1] - q[1]) < dy]
if 'k' in PH:   # the guards round Jaws's door first: their bullets and grenades wreck the mainframe
    hold(g, 1, 13, 'Y') or hold(g, 1, 4, 'Y'); say('gun in hand', hand(g, 1))
    if ammo(g, 1)[1] < 60: give_ammo(1, 1, 100); say('SHORTCUT: 9 mm rounds put back')
    if ammo(g, 1)[3] < 200: give_ammo(1, 3, 300); say('SHORTCUT: 300 rifle rounds put into the guest pocket')
    quiet, T = 0, time.time()
    while quiet < 2 and time.time() - T < 100:
        n = around((-1300, 280, 0), 1500); say('guards near the door', n)
        if up('at the door') or hand(g, 1) not in (4, 13): hold(g, 1, 13, 'Y') or hold(g, 1, 4, 'Y')
        if n: quiet = 0; hunt(P, 1, n, secs=30, rng=900)
        else: quiet += 1; warp(g, 26, face=(-1000, 0)); time.sleep(3)
    hold(g, 1, 4, 'Y')
    warp(g, 26, face=(-1440, 1))
def watch_main(stop, out):
    """Every 50 ms: the mainframe's state and damage words on the host, and the guards that are acting near."""
    o = tags[19][0]; last = None; T = time.time()
    while not stop.is_set():
        v = ('%02X' % h.u8(o + 2), round(h.f32(o + 0x74), 1), round(h.f32(o + 0x78), 1))
        if v != last:
            near = sorted((round(d2(c[2], tags[19][5])), chrnum(h, c), c[3], [round(q) for q in c[2]]) for c in chrs(h) if hostile(h, c, ()) and c[3] not in (4, 5))[:4]
            out.append((round(time.time() - T, 2), v, near, 'guest', [round(q) for q in bpos(g, 1)])); last = v
        time.sleep(0.05)
if 'm' in PH:
    stop, seen = threading.Event(), []; threading.Thread(target=watch_main, args=(stop, seen), daemon=True).start()
    fix('before the floppy'); q = tags[19][5]; say('floppy in hand', hold(g, 1, 50, 'B') or hold(g, 1, 50, 'Y'), 'mainframe state %02X' % h.u8(tags[19][0] + 2)); snap(g, 1, bpos(g, 1)[0] - 300, bpos(g, 1)[1] - 100, bpos(g, 1)[2]); inside()
    go(1, [(-1480, 20), (-1565, 145)], near=50, secs=3); e = snap(g, 1, *q, rounds=2)
    for b in ('FIRE=6', 'FIRE=6', 'A', 'FIRE=6'):
        g.send(b); time.sleep(0.8); say('  %s: at' % b, [round(v) for v in bpos(g, 1)], 'dist %.0f aim %.1f %.1f' % (d2(bpos(g, 1), q), *e), 'hand', hand(g, 1), 'mainframe %02X' % g.u8(tags[19][0] + 2), flags(P))
        if F() & 0x1000: break
    stop.set(); time.sleep(0.2); print(*['    mainframe %s' % (r,) for r in seen[:40]], sep='\n', flush=True)
    say('OK' if F() & 0x1000 else 'NOT DONE', 'mainframe'); P.shot('mainframe'); coop_log('gadget', 2)
if 't' in PH:
    up('before the tape')
    q = tags[12][5]; inside(); walk(1, (-1500, -30)); walk(1, (-1580, q[2])); snap(g, 1, *q); P.shot('dat')
    for k in range(3):
        g.send('A'); time.sleep(0.4); burst('tape', 4, 0.3); say('  guest at', [round(v) for v in bpos(g, 1)], inv(g, 1))
        if any(v == 'p%08X' % tags[12][4] for v in inv(g, 1)): break
        go(1, [(q[0], q[2])], near=20, secs=2); snap(g, 1, *q)
    say('tag 12 in the world: host', any(r[0] == tags[12][4] for r in props(h)), 'guest', any(r[0] == tags[12][4] for r in props(g)))
if 'm' in PH or 't' in PH: P.report('mainframe and tape')
if 'd' in PH:
    say('guest before', inv(g, 1)); die(1); fix('after the respawn'); say('guest after', inv(g, 1)); P.report('after the death')
def console(who):
    up('before the console')
    f = F(); ok = use(who, 11, near_pads(X[who], tags[11][5], 40, 400, dy=160, n=5))
    say('hall console by', NAME[who], ok); texts(2)
    for k in range(8): time.sleep(3); doors('+%d s' % (3 * k + 3))
    P.report('hall console by ' + NAME[who])
if 'c' in PH: console(1); P.shot('bay')
if 'C' in PH: console(0); P.shot('bay2')
if 'T' in PH:   # what B offers the guest with the tape in the pocket (73 = the tape)
    r = []
    for k in range(6): g.send('B'); time.sleep(1.2); r.append(hand(g, 1))
    say('B gives the guest', r, 'Rename list', ['%X/%X' % (x.u32(player(x, 0) + 4764), x.u32(player(x, 1) + 4764)) for x in X])
if 'l' in PH:
    fix('before the tape'); q = tags[15][5]; say('tape in hand', hold(g, 1, 73, 'B'), inv(g, 1))
    for k in range(8):
        if up('at the launch computer'): fix(); hold(g, 1, 73, 'B')
        warp(g, 45, face=(q[0], q[2])); snap(g, 1, *q, rounds=2); go(1, [(-6780, 750)], near=30, secs=2); e = snap(g, 1, *q, rounds=2); g.send('FIRE=6'); time.sleep(1.2)
        say('  DAT used on the launch computer, dist %.0f aim %.1f %.1f hand %d' % (d2(bpos(g, 1), q), *e, hand(g, 1)), flags(P))
        if coop_log('gadget', 1): break
    until(lambda: F() & 0x2000 and F(g) & 0x2000, 12, 'launch flag 0x2000 on both'); P.shot('launch'); P.report('launch')
    T = time.time()
    if not F() & 0x10100:   # the bay is shut: the countdown stands at 10 s until it is open
        for t in (12, 22, 30, 38): time.sleep(max(0, T + t - time.time())); P.shot('count%d' % t); say('  %d s after the launch flag' % t, flags(P))
if 'e' in PH:
    up('before the ending')
    say('END', ending(P, 120, shots=(2, 8, 15, 22, 27, 30, 33, 36, 39, 42, 45, 48, 52, 56))); P.report('after')
say('crashed', crashed(P))
