# ctlend.py <T> <M> <R> <tag> [who 0/1]: Control's closing scene alone. SHORTCUTS: mainframes by the test command, Natalya's flags written into the
# host's memory; then the Bond of <who> steps into the lift room (pad 168). Logs the lift doors (tags 28, 29) and the Bonds' bodies ~10 times a second.
import sys, threading
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
from poke import Poker
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; who = int(sys.argv[5]) if len(sys.argv) > 5 else 1
wait_fp(P); settle(P); tags = tagged(P, 40)
for t in (28, 29): print('door tag', t, tags[t][:5], [round(v) for v in tags[t][5]], door_text(P, tags[t][0]))
for t in range(21, 27): g.send('CVAR=ge_coop_test_obj_tag=%d' % t); time.sleep(1.2)
say('mainframes', [destroyed(h, tags[t][0]) for t in range(21, 27)], [destroyed(g, tags[t][0]) for t in range(21, 27)])
Poker(h).w32(STAGE_FLAGS, h.u32(STAGE_FLAGS) | 0x5000); time.sleep(1.5); P.report('ready')
o = 1 - who; y = (h, g)[o]  # the other Bond is down, not back yet, when this one leaves
y.send('CVAR=ge_coop_test_god=false'); time.sleep(0.5)
for k in range(8):
    if y.u32(player(y, o) + 480): break
    y.send('HARM=2'); time.sleep(1)
say('the other Bond down:', bool(y.u32(player(y, o) + 480)), 'after', k, 'hits'); time.sleep(4); P.shot('down')
x = (h, g)[who]; warp(x, 168); step(x, 6)
t0 = time.time()
while time.time() - t0 < 40 and not (h.u32(CAM) == 7 and g.u32(CAM) == 7): time.sleep(0.02)
T = time.time(); say('scene on both after %.1f s' % (T - t0)); shots = [0.8, 2.5, 4.0, 5.5]; last = None
def body(y, i):
    p = player(y, i); pr = y.u32(p + 428) if p else 0; c = y.u32(pr + 8) if pr else 0
    return '%d,%d,%d hid %d' % (y.f32(pr + 12), y.f32(pr + 16), y.f32(pr + 20), bool(y.u32(c + 0x14) & 0x400)) if c else 'none'
def pics():
    for k, s in enumerate(shots):
        time.sleep(max(0, T + s - time.time())); P.shot('scene%d' % k)
def presses():
    for s in (1.5, 3, 4.5): time.sleep(max(0, T + s - time.time())); y.send('START')
threading.Thread(target=presses, daemon=True).start()
threading.Thread(target=pics, daemon=True).start()
while time.time() - T < 14 and h.stage() == 23:
    s = ' | '.join('%s doors %.2f %.2f Bonds [%s] [%s]' % (n, y.f32(tags[28][0] + 0xB4), y.f32(tags[29][0] + 0xB4), body(y, 0), body(y, 1)) for y, n in ((h, 'host'), (g, 'guest')))
    if s != last: print('  %.1f' % (time.time() - T), s); last = s
    time.sleep(0.1)
say('END', ending(P, 30)); say('crashed', crashed(P))
