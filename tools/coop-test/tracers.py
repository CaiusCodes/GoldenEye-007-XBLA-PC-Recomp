# tracers.py <tools> <M> <R> <tag> [host|guest]: that Bond (default guest) shoots on Train, seen on the other PC. The tracer on his
# body (chr+384) has to end after each shot, with the watch laser and with a gun, and the laser's has to live for one picture.
# (Before 2026-12-24 it was never aged and stayed for good.) Pictures: <tag>_gun_*, <tag>_laser_* in the watcher's screenshots.
# NET_STAGE=25 bash coopn.sh 2 tr --ge_coop_test_difficulty=0 --ge_coop_skip_intro=true --ge_coop_test_god=true
# Between two machines (twopc.py): script "tracers.py <tag> [host|guest] far". Reading the Deck over SSH misses many of the short
# tracers, so there a few seen are enough.
import os, sys
if 'far' in sys.argv:
    D, M = os.path.dirname(os.path.abspath(__file__)), sys.argv[1].rstrip('/')
    sys.argv[1:2] = [D, M, M + '/results']
sys.path.insert(0, sys.argv[1] + '/missions/lane3')
from l3lib import *
FAR = 'far' in sys.argv
T = L3()
T.wait_play()
tag, who = sys.argv[4], 0 if 'host' in sys.argv[5:] else 1  # who shoots
s, w, see = T.x[who], T.x[1 - who], 1 - who
warp(s, 19, face=(-1858, 33)); time.sleep(.5)
gx, gy, gz = bpos(s, who)
warp(w, 174, face=(gx, gz)); time.sleep(.5)
hx, hy, hz = bpos(w, see)
print('shooter', who, (round(gx), round(gz)), 'watcher', (round(hx), round(hz)), 'gap', round(math.hypot(gx - hx, gz - hz)))


def tracer():
    b = w.u32(w.u32(player(w, who) + 428) + 8) + 384
    return w.u8(b), w.u8(b + 1), round(w.f32(b + 28)), round(w.f32(b + 40))


def shots(name, n):
    k = math.hypot(hz - gz, hx - gx)
    T.aim(who, (gx + 120 * (hz - gz) / k, gy - 60, gz - 120 * (hx - gx) / k), tol=2, steps=14)
    T.aim(see, (gx, gy - 25, gz), tol=2, steps=14)
    w.send('CAPTURE=%s_%s_before' % (tag, name)); time.sleep(.4)
    s.send('FIRE=%d' % n)
    t = p = time.time(); alive, seen, was, shown, pic = 0.0, 0, False, [], 0
    while time.time() - t < .4 + .22 * n:
        now = time.time(); on = tracer()[0] < 128
        if on:
            alive += now - p
            if not was: shown.append(0.0)
            shown[-1] += now - p
        was, p = on, now
        if now - t > .09 * pic:
            w.send('CAPTURE=%s_%s_%03d' % (tag, name, pic)); pic += 1
    time.sleep(2); v = tracer()
    w.send('CAPTURE=%s_%s_later' % (tag, name)); time.sleep(.5)
    long = [x for x in shown if x > .004]
    print(name, 'weapon', w.u32(player(w, who) + 2344), n, 'shots; tracer seen', len(long), 'times, longest %.3f s, all %.2f s' % (max(shown or [0]), alive))
    print('   2 s after the last shot:', v, '-> STAYS' if v[0] < 128 else '-> gone')
    # guards' hits keep the shooter from firing now and then, so not every trigger pull is a shot
    return v[0] >= 128 and len(long) >= (1 if name == 'gun' else 3 if FAR else n // 2)


ok = [shots('gun', 5)]
print('laser in hand', hold(s, who, 23, 'Y')); time.sleep(1); ok.append(shots('laser', 20))
print('PASS' if all(ok) else 'FAIL', ok)
