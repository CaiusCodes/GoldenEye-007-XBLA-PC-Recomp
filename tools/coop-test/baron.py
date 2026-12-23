# Egyptian's Baron Samedi (chr numbers 0x14, 0x15, 0x16): do the guest's copies carry the script's numbers, and does the
# objective wait until the third one is dead? The guest kills them with ge_coop_test_hit. baron.py T M R tag (NET_STAGE=32)
import sys, time
sys.path.insert(0, sys.argv[1])
from objlib import *
from natlib import *
from poke import Poker
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
FL = 0x83062BC4; t0 = time.time()
num = lambda x, c: x.u32(c) >> 16
def find(x, n):
    for prop, c, pos, act in chrs(x):
        if num(x, c) == n: return prop, c, pos, act
    return None
def state(what):
    print('%6.1f %s: flags %08X %08X | numbers over 0x13 host %s guest %s' % (time.time() - t0, what, h.u32(FL), g.u32(FL),
          ['%X' % num(h, c) for _, c, _, a in chrs(h) if 0x13 < num(h, c) < 256], ['%X' % num(g, c) for _, c, _, a in chrs(g) if 0x13 < num(g, c) < 256]), flush=True)
    P.report(what)
state('start')
for n in (0x14, 0x15, 0x16):
    t = time.time()
    while not find(h, n) and time.time() - t < (4 if n == 0x14 else 40): time.sleep(0.2)
    b = find(h, n)
    if not b:
        print('no Baron %X on the host' % n); continue
    state('Baron %X is there, on the guest: %s' % (n, bool(find(g, n))))
    if n == 0x16:
        for k in range(5): time.sleep(3); state('third Baron alive on the host: %s' % bool(find(h, n)))
    Poker(h).w32(find(h, n)[1] + 0xFC, 0x40A00000 if n == 0x14 else 0x42380000)  # 5 of 20, 46 of 50
    t = time.time(); g.send('CVAR=ge_coop_test_hit=100'); last = None
    while time.time() - t < 110:
        b = find(h, n)
        if not b or b[3] in (4, 5): break
        hp = (round(h.f32(b[1] + 0xFC), 1), round(h.f32(b[1] + 0x100), 1))
        if hp != last: print('      %5.1f damage/health of %X: %s, act %d, guest %d away' % (time.time() - t0, n, hp, b[3], d2(bpos(g, 1), b[2])), flush=True); last = hp
        if d2(bpos(g, 1), b[2]) > 350:
            near = pads_near(h, b[2][0], b[2][2], 40, 350, b[2][1], 250)
            if near: warp(g, near[0][1], face=(b[2][0], b[2][2]))
        time.sleep(0.4)
    g.send('CVAR=ge_coop_test_hit=0')
    state('Baron %X down' % n)
t = time.time()
while time.time() - t < 25 and not h.u32(FL) & 0x4000: time.sleep(0.5)
state('end')
print('guest log:', P.log_lines('COOPB', 'level script set flags', 5))
