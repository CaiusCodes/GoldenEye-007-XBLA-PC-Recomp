# b1crash.py <n>: guest takes the key, throws it, picks it up again...; a second reader watches every prop's model on the guest's PC
import sys, threading, collections, datetime
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
boot(P); N = Nav(g); o = P.tag_obj(4)
bad = collections.OrderedDict(); stop = False; ring = collections.deque(maxlen=60)
def watch():
    while not stop:
        try:
            p = g.u32(0x82F1F9B4) if False else HEAD(); n = 0; now = datetime.datetime.now().strftime('%H:%M:%S.%f')[:-3]
            while p and n < 600:
                t = g.u8(p); ob = g.u32(p + 8); fl = g.u8(p + 1); m = None
                if t in (1, 2, 4) and ob: m = g.u32(ob + 20)
                elif t in (3, 6) and ob: m = g.u32(ob + 28)
                if m is not None:
                    hd = g.u32(m + 8) if m else None
                    if not m or not hd:
                        k = (p, t, ob, m, hd)
                        if k not in bad: bad[k] = (now, 'prop %X type %d flags %02X obj %X objtype %s model no %s modelptr %X head %s pos %s' % (p, t, fl, ob, g.u8(ob + 3), (g.u32(ob + 4) or 0) >> 16, m or 0, hd, [round(g.f32(p + 12 + 4 * j)) for j in range(3)]))
                if ob == o: ring.append((now, t, fl, '%X' % (m or 0), '%X' % (g.u32(m + 8) or 0) if m else '-', '%X' % (g.u32(o + 100) or 0), '%X' % (g.u32(p + 28) or 0), [round(g.f32(p + 12 + 4 * j)) for j in range(3)]))
                p = g.u32(p + 40); n += 1
        except TypeError: return
import re as _re
src = open(sys.argv[1] + '/../../src/ge_coop_net.cpp').read(); PL = int(_re.search(r'kPropList\s*=\s*(0x[0-9A-Fa-f]+)', src)[1], 16)
def HEAD(): return g.u32(PL)
def show(why):
    print(why); [print('  ', v[0], v[1]) for v in list(bad.values())[-12:]]; print('   key:'); last = None
    for r in ring:
        if r[1:] != last: print('    ', r); last = r[1:]
def key(x):
    p = x.u32(o + 16); return [round(x.f32(p + 12 + 4 * k)) for k in range(3)] if p else None
th = threading.Thread(target=watch, daemon=True); th.start(); time.sleep(1); print('models missing before the key:', len(bad)); [print('  ', v) for v in list(bad.values())[:6]]; bad.clear()
warp(g, 0x49); time.sleep(.4); q = chr_num(g, 14)
if q: kill(g, 1, q, secs=8)
for n in range(int(sys.argv[5])):
    p = g.u32(o + 16); pos = [round(g.f32(p + 12 + 4 * k)) for k in range(3)] if p else None
    for t in range(4):
        if n == 0: N.go(g, 1, (1190 + 20 * (t % 3), 120, 830 - 8 * t), near=30, secs=12)
        elif pos: N.go(g, 1, (pos[0], pos[1] - 10, pos[2]), near=22, secs=10)
        g.send('FARM'); time.sleep(.3)
        if 'w61' in inv(P)[1]: break
    if 'w61' not in inv(P)[1]: print(n, 'not picked up from', pos); warp(g, 0x49); continue
    if n == 0: hold(g, 1, 46, 'B'); time.sleep(1.6); g.send('FIRE=1'); time.sleep(2.5)
    hold(g, 1, 61, 'B'); time.sleep(1.6)
    if n % 2 == 0: face(g, 1, (900, 100, 900), tol=2)
    g.send('FIRE=1'); t0 = time.time()
    while time.time() - t0 < 4:
        time.sleep(.1)
        if not g.alive() or g.u32(0x82F1E71C) is None: show('GUEST GONE after throw %d' % n); sys.exit()
    pp = g.u32(o + 16); print(n, 'thrown, lies at', [round(g.f32(pp + 12 + 4 * k)) for k in range(3)] if pp else None, 'missing models seen', len(bad), 'no-file lines', len(grep(P, 'COOPB', 'has no file', 50)), 'host key', key(h), 'inv', inv(P)[1][-24:])
    if grep(P, 'COOPB', 'has no file', 5): show('LINE SEEN after throw %d' % n)
    if not pp: show('KEY GONE after throw %d' % n); break
stop = True; show('no crash')
