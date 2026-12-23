# Frigate: tracker by one player (item on both PCs), then that player or the other dies far from the start. frres.py ... <tag> <tracker guest|host> <who dies guest|host>
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; tr, die = sys.argv[5], sys.argv[6]
boot(P); compare(P, 'start'); N = {h: Nav(h, False), g: Nav(g, False)}
W = lambda who: (g, 1, 'COOPB') if who == 'guest' else (h, 0, 'COOPA')
def settle(i, secs=12):
    t0 = time.time()
    while time.time() - t0 < secs:
        a, b = bondpos(h, i), bondpos(g, i)
        if sum((p - q) ** 2 for p, q in zip(a, b)) ** .5 < 60: return round(time.time() - t0, 1)
        time.sleep(.2)
    return 'NOT together: host %s guest %s' % ([round(v) for v in a], [round(v) for v in b])
def walk(x, p, par=0, dep=0, out=None):
    out = [] if out is None else out; n = 0
    while p and n < 3000:
        n += 1
        if x.u8(p) == 4:
            o = x.u32(p + 8)
            if o and x.u8(o + 128) in (27, 47): out.append('item %d model %d on %08X run %08X' % (x.u8(o + 128), x.u32(o + 4) >> 16, par, x.u32(o + 100)))
        c = x.u32(p + 36)
        if c and dep < 3: walk(x, c, p, dep + 1, out)
        p = x.u32(p + 40)
    return out
if tr != 'none':
    x, i, f = W(tr); o = P.tag_obj(0); p = x.u32(o + 16); pos = [x.f32(p + 12 + 4 * k) for k in range(3)]; print('helicopter prop %08X' % p)
    x.send('FARM'); warp(x, 128); time.sleep(.5); N[x].go(x, i, (pos[0], pos[1] - 90, pos[2] + 260), near=60, secs=15); x.send('FARM')
    print('   together after', settle(i)); print('   before: host', walk(h, h.u32(0x82F3038C)), 'guest', walk(g, g.u32(0x82F3038C)))
    hold(x, i, 47, 'B'); time.sleep(1.7); face(x, i, (pos[0], pos[1] + 30, pos[2]), tol=1.5); print('   holds', held(x, i)); x.send('FIRE=1'); time.sleep(4)
    print('   after: host', walk(h, h.u32(0x82F3038C)), 'guest', walk(g, g.u32(0x82F3038C))); P.report('tracker by the ' + tr); P.shot('tracker'); print('   ', inv(P, f)[i])
if die != 'none':
    x, i, f = W(die); y, j, _ = W('host' if die == 'guest' else 'guest')
    y.send('FARM'); warp(y, 115); time.sleep(.5); N[y].go(y, j, (310, 100, -4615), near=30, secs=20, open_doors=False); y.send('FARM')
    x.send('FARM'); warp(x, 46); time.sleep(.5); print('   together: %s, %s' % (settle(0), settle(1))); time.sleep(3)
    print('   before the death: %s dies at %s, the other stands at %s' % (die, [round(v) for v in bondpos(x, i)], [round(v) for v in bondpos(y, j)]))
    x.send('CVAR=ge_coop_test_god=false'); time.sleep(.4); x.send('HARM=2'); t0 = time.time(); last = None; n = 0
    while time.time() - t0 < 25:
        s = (x.u32(player(x, i) + 480) if player(x, i) else None, h.u32(0x82F1F920), g.u32(0x82F1F920))
        if s != last: last = s; print('   %5.1f %s down=%s cam host %s guest %s' % ((time.time() - t0, die) + s), flush=True)
        if s[0] and time.time() - t0 > 3 + 1.3 * n: x.send('START'); n += 1
        if grep(P, 'COOPA', 'mission over', 1): break
        time.sleep(.2)
    for c in ('COOPA', 'COOPB'):
        for l in grep(P, c, 'respawns at|respawn player|mission over|level.s end asked', 6): print('  ', c, l[12:24], l.split('GECOOP')[-1][:150])
