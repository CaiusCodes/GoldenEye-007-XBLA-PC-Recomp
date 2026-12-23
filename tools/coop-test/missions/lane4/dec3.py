# dec3.py <T> <M> <R> <tag> [who=2] [pad=100] [secs=14]: one use of the decoder on door tag 38, the door watched on every PC (open amount, state bits, lock)
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); who = int(sys.argv[5]) if len(sys.argv) > 5 else 2; pad = int(sys.argv[6]) if len(sys.argv) > 6 else 100; secs = float(sys.argv[7]) if len(sys.argv) > 7 else 14
x = P.xs[who]; settle(P); T = tagged(P, 40); d = T[38]; q = d[5]
say('door 38 prop %08X, prop type on each PC' % d[4], [y.u8(d[4]) for y in P.xs], '; tank tag 1 prop type', [y.u8(T[1][4]) for y in P.xs], '|', door_text(P, d[0]), 'state', ['%08X' % y.u32(d[0]) for y in P.xs])
t = time.time()
while time.time() - t < 20 and max(y.f32(d[0] + 0xB4) for y in P.xs) > 0.01: time.sleep(0.2)
say('shut on every PC:', [round(y.f32(d[0] + 0xB4), 2) for y in P.xs])
if 'give' in sys.argv: x.send('CVAR=ge_coop_test_give_item=38'); time.sleep(1.5); say('TEST ITEM given', inv(x, who))
say('in hand', hold(x, who, 38, 'B'), hand(x, who))
warp(x, pad, face=(q[0], q[2])); walk_to(x, who, q[0], q[2], near=110, steps=12); snap(x, who, q[0], bpos(x, who)[1] - 10, q[2]); together(P, 5)
say(NAME[who], 'stands %.0f from the door' % d2(bpos(x, who), q)); x.send('FIRE=1'); t = time.time(); last = None
while time.time() - t < secs:
    s = tuple((round(y.f32(d[0] + 0xB4), 2), y.u8(d[0] + 2), y.u32(d[0] + 0x9C)) for y in P.xs)
    if last is None or any(abs(a[0] - b[0]) > 0.12 or a[1:] != b[1:] or (a[0] != b[0] and (a[0] in (0, 0.95) or b[0] in (0, 0.95))) for a, b in zip(s, last)): print('   %5.2f s' % (time.time() - t), '  '.join('%s open %.2f state %02X lock %d' % ((NAME[i],) + v) for i, v in enumerate(s)), flush=True); last = s
    time.sleep(0.05)
P.shot('dec3'); say('end', door_text(P, d[0]))
