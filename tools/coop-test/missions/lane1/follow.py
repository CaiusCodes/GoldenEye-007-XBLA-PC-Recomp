# follow.py: walk player i of copy x behind a chr along the chr's own trail, the gun pointed at him
import math, time
from objlib import yaw, bondpos, player
from nav import drive, turn, eye, pitch


def yaw_err(x, i, p):
    b = bondpos(x, i)
    want = math.degrees(math.atan2(-(p[0] - b[0]), p[2] - b[2]))
    return (want - yaw(x, i) + 540) % 360 - 180


def follow(x, i, find, secs, stop, near=125, log=None, tick=None, period=2.0, nav=None):
    """find() -> (x, y, z) or None; stop() -> True ends it"""
    go0 = 0; t0 = time.time(); trail = []; said = 0; lastb = None; still = 0; pressed = 0
    while time.time() - t0 < secs:
        p = find()
        if p is None or stop(): return
        if tick: tick()
        if not trail or math.hypot(p[0] - trail[-1][0], p[2] - trail[-1][2]) > 45: trail.append(p)
        b = bondpos(x, i); d = math.hypot(p[0] - b[0], p[2] - b[2])
        while len(trail) > 1 and math.hypot(trail[0][0] - b[0], trail[0][2] - b[2]) < 75: trail.pop(0)
        # shortcut: a later point of the trail that is close by
        for k in range(len(trail) - 1, 0, -1):
            if math.hypot(trail[k][0] - b[0], trail[k][2] - b[2]) < 90 and abs(trail[k][1] - b[1]) < 140: trail = trail[k:]; break
        w = p if d < 330 else trail[0]
        e = yaw_err(x, i, w); a = abs(e); f = 12
        if lastb and go0 and math.hypot(b[0] - lastb[0], b[2] - lastb[2]) < 12: still += 1
        else: still = 0
        lastb = b
        if still >= 2 and time.time() - pressed > 1.2: x.send('A'); pressed = time.time()   # a door
        if nav and (still > 14 or d > 700):
            nav.go(x, i, (p[0], p[1] - 60, p[2]), near=130, secs=7); x.send('FARM'); trail = []; still = 0; continue
        v = 32767 if a > 40 else 28000 if a > 22 else 22000 if a > 9 else 16000 if a > 3 else 0
        go = 32767 if d > near and a < 45 else 0
        go0 = go
        ex, ey, ez = eye(x, i); ep = max(-60, min(60, math.degrees(math.atan2(p[1] + 12 - ey, max(20, math.hypot(p[0] - ex, p[2] - ez)))))) - pitch(x, i); ap = abs(ep)
        vp = 28000 if ap > 25 else 22000 if ap > 9 else 16000 if ap > 2.5 else 0
        drive(x, f, ly=go, rx=int(math.copysign(v, e)) if v else 0, ry=int(math.copysign(vp, ep)) if vp else 0, lead=5)
        if time.time() - said > period and log: log(time.time() - t0, p, d, a); said = time.time()
        time.sleep(f / 60.0 + .06)
