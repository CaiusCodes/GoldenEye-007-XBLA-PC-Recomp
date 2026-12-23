# Cradle's closing scene with Trevelyan's fall (list 041D), started by the host or the guest: crscene.py T M R tag host|guest
# That Bond chases Trevelyan with test hits to the last platform and kills him there; script flag 28 ("he fell to the end") is set on both PCs,
# as his last stand sets it. Then the Bond stands in the lowest platform's room and the scene starts on his PC first. Pictures of both.
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3]); ARGS = sys.argv[4:]; who = 1 if 'guest' in sys.argv else 0; sys.argv = sys.argv[:5]
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.wait_flag(0x400, 60, both=True); X = T.x; me = X[who]
for x in X: x.send('CVAR=ge_coop_test_set_flag=28')
def down(): p = player(me, who); return p and me.u32(p + 480) != 0
def up():
    if down():
        print('  down, START'); time.sleep(4)
        for _ in range(8):
            if not down(): break
            me.send('START'); time.sleep(1.2)
cams = lambda: [x.u32(0x82F1F920) for x in X]
t = time.time()
while T.alive(0) and time.time() - t < 200 and 7 not in cams():
    up(); c = T.chr(0)
    if not c: break
    q = c[2]; low = q[1] < -1200
    pads = pads_near(h, q[0], q[2], 60 if low else 150, 900, y=q[1], dy=160) or pads_near(h, q[0], q[2], 150, 1200, y=q[1], dy=500)
    if pads: warp(me, pads[0][1], face=(q[0], q[2])); time.sleep(.3); low and me.send('CVAR=ge_coop_test_hit=6'); T.snipe(who, 0, shots=6 if low else 4, gap=.25)
    time.sleep(.2)
print('Trevelyan alive', T.alive(0), T.flagtext(), 'cameras', cams(), '%.0f s' % (time.time() - t), flush=True)
if 'lag' in ARGS:   # the finishing guest's place reaches the host late, so his own scene is first
    g.send('CVAR=ge_coop_test_rtt_ms=400'); time.sleep(1)
t0 = time.time(); n = 0; last = None; w = 0
while time.time() - t0 < 75 and h.u32(0x8272B35C) == 12:
    s = cams()
    if s != last: print('  %5.2f cameras %s' % (time.time() - t0, s), flush=True); last = s
    if 7 in s:
        if n == 0: t0 = time.time()
        if time.time() - t0 >= 1.0 * n and n < 16: T.shot('sc%02d' % n); n += 1
    elif n == 0 and time.time() - w > 6:
        up(); q = bondpos(me, who)
        if not -2700 < q[1] < -2300: warp(me, 116); print('  into the lowest room')
        w = time.time()
    time.sleep(.03)
print('debrief', T.ending('end', 40)); P.report('end')
