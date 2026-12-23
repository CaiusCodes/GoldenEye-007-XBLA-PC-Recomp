# Bunker 1: data thief on mainframe tag 7, both players from the same spot. b1dt.py ... <tag> guest,host (order)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
for x in (h, g): x.send('FARM')
time.sleep(.6); g.send('CVAR=ge_coop_test_list_tags=100'); time.sleep(1.8)
o = P.tag_obj(7); N = {h: Nav(h, False), g: Nav(g, False)}; SPOT = (-1213, 165, 719)
print('mainframe 7 %08X destroyed host %s guest %s, state host %02X guest %02X' % (o, destroyed(h, o), destroyed(g, o), h.u8(o + 2), g.u8(o + 2)))
def st():
    l = grep(P, 'COOPA', 'objectives: status', 1); return l[-1].split('status ')[1][:5] if l else '-'
for who in sys.argv[5].split(','):
    x, i = (g, 1) if who == 'guest' else (h, 0); y = h if x is g else g
    h.send('CVAR=ge_coop_test_target=%d' % (1 - i)); time.sleep(.3); y.send('FARM'); warp(y, 1); time.sleep(.3)
    for t in range(5):
        warp(x, 83); time.sleep(.6); hold(x, i, 55, 'B'); time.sleep(1.7)
        N[x].go(x, i, SPOT, near=14, secs=8); x.send('FARM'); face(x, i, (-1355, 240, 664), tol=1); b = bondpos(x, i); d = d2(b, SPOT)
        if d > 110: print('   %s try %d: %d from the spot at %s, not counted' % (who, t, d, [round(v) for v in b])); continue
        P.shot('dt_%s%d' % (who, t)); x.send('FIRE=1'); s = [set(), set()]
        for _ in range(40): time.sleep(.05); s[0].add(h.u8(o + 2)); s[1].add(g.u8(o + 2))
        time.sleep(3); print('   %s try %d: %d from the spot at %s, holds %s, state host %s guest %s, status %s' % (who, t, d, [round(v) for v in b], held(x, i), ['%02X' % v for v in s[0]], ['%02X' % v for v in s[1]], st()))
        if any(v & 0x40 for v in s[0] | s[1]): break
P.report('data thief'); h.send('CVAR=ge_coop_test_target=-1')
for c in ('COOPA', 'COOPB'): print(c, [l[12:24] + l.split('GECOOP')[-1][:110] for l in grep(P, c, 'gadget: player', 4)])
