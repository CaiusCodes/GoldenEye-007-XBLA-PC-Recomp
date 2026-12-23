# Cradle's closing scene with Trevelyan's fall, on the finishing guest's PC first: crfirst.py T M R tag [lag]
# No fight: Trevelyan's number is changed in both PCs' memory, so the level's script finds him gone; script flag 28 is set as his last stand
# sets it; with lag the host hears of the guest's place late. Then the guest goes into the lowest platform's room. Pictures of both PCs.
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3]); LAG = 'lag' in sys.argv; sys.argv = sys.argv[:5]
from l3lib import *
from poke import Poker
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.wait_flag(0x400, 60, both=True)
for x in T.x: x.send('CVAR=ge_coop_test_set_flag=28')
for x in T.x:
    prop = x.u32(0x82F3038C); n = 0
    while prop and n < 4000:
        if x.u8(prop) == 3:
            c = x.u32(prop + 4) or x.u32(prop + 8)
            for c in {x.u32(prop + 4), x.u32(prop + 8)}:
                if 0x40000000 < c < 0x90000000 and x.u32(c + 24) == prop and x.u32(c) >> 16 == 0:
                    Poker(x).w32(c, 99 << 16 | x.u32(c) & 0xFFFF); print('number changed', '%08X' % c); n = 9999; break
        prop = x.u32(prop + 40); n += 1
t = time.time()
while time.time() - t < 30 and not all(x.u32(0x83062BC4) & 0x100 for x in T.x): time.sleep(.1)
print('gone', T.flagtext())
if LAG: g.send('CVAR=ge_coop_test_rtt_ms=400'); h.send('CVAR=ge_coop_test_rtt_ms=400'); time.sleep(1.5)
warp(g, 116); t0 = time.time(); last = None; n = 0
while time.time() - t0 < 75 and h.u32(0x8272B35C) == 12:
    s = [x.u32(0x82F1F920) for x in T.x]
    if s != last: print('  %5.2f cameras %s' % (time.time() - t0, s), flush=True); last = s
    if 7 in s:
        if n == 0: t0 = time.time()
        if time.time() - t0 >= 1.0 * n and n < 16: T.shot('sc%02d' % n); n += 1
    time.sleep(.01)
print('debrief', T.ending('end', 40)); P.report('end')
