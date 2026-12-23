# Cradle's last stand with no Bond left on the last platform: does Trevelyan stay there?  crstay.py T M R tag
# The host chases him down (test hits), goes back up to the bridge for 60 s, then comes down again and kills him; the scene must follow.
import sys; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.wait_flag(0x400, 60, both=True); who = 0; me = h
def down(i=0): p = player(T.x[i], i); return p and T.x[i].u32(p + 480) != 0
def up(i=0):
    if down(i):
        time.sleep(4)
        for _ in range(8):
            if not down(i): break
            T.x[i].send('START'); time.sleep(1.2)
def lst(): c = T.chr(0); return h.u32(c[1] + 0x104) if c else 0
def chase(stop):
    t = time.time()
    while T.alive(0) and time.time() - t < 200 and h.u32(0x82F1F920) != 7:
        up(); c = T.chr(0)
        if not c or stop(c): break
        q = c[2]; low = q[1] < -1200
        pads = pads_near(h, q[0], q[2], 60 if low else 150, 900, y=q[1], dy=160) or pads_near(h, q[0], q[2], 150, 1200, y=q[1], dy=500)
        if pads: warp(me, pads[0][1], face=(q[0], q[2])); time.sleep(.3); T.snipe(who, 0, shots=6 if low else 4, gap=.25)
        time.sleep(.2)
chase(lambda c: 0x82CF4570 <= lst() < 0x82CF46B0)
c = T.chr(0); print('last stand:', c and [round(v) for v in c[2]], '%08X' % lst(), flush=True)
up(); warp(h, 60); far = 0
for k in range(30):
    time.sleep(2); c = T.chr(0)
    if not c: print('gone'); break
    q = c[2]; far = max(far, abs(q[1] + 2480))
    if k % 5 == 0: print('  %2d s Trevelyan %s list %08X, host %s guest %s' % (2 * k, [round(v) for v in q], lst(), [round(v) for v in bondpos(h, 0)], [round(v) for v in bondpos(g, 1)]), flush=True)
print('STAYED' if far < 300 else 'LEFT', round(far), T.flagtext())
chase(lambda c: False); print('Trevelyan alive', T.alive(0), T.flagtext())
t = time.time(); w = 0
while time.time() - t < 60 and h.u32(0x82F1F920) != 7:
    if time.time() - w > 6:
        up(); q = bondpos(h, 0)
        if not -2700 < q[1] < -2300: warp(h, 116)
        w = time.time()
    time.sleep(.1)
print('cameras', h.u32(0x82F1F920), g.u32(0x82F1F920)); print('debrief', T.ending('end', 60)); P.report('end')
