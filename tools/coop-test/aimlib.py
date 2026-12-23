# Shared helpers: guards list, aim a Bond at a guard using the look direction.
import time, math
def guards(g):
    out = []; p = g.u32(0x82F3038C); n = 0
    while p and n < 400:
        if g.u8(p) == 3:
            r = g.u32(g.u32(g.u32(p + 8) + 28) + 0x10)
            out.append((g.f32(r + 8), g.f32(r + 12), g.f32(r + 16), p))
        p = g.u32(p + 40); n += 1
    return out
def look(g, gp):  # player+0x254 yaw deg, +0x25C cos, +0x260 sin; forward (x, z) = (-sin, cos)
    return -g.f32(gp + 0x260), g.f32(gp + 0x25C)
def bondpos(g, gp):
    prop = g.u32(gp + 428); return g.f32(prop + 12), g.f32(prop + 16), g.f32(prop + 20)
def err(g, gp, target):
    x, y, z = bondpos(g, gp)
    gx, gy, gz = [(a, b, c) for a, b, c, q in guards(g) if q == target][0]
    lx, lz = look(g, gp)
    want = math.atan2(gx - x, gz - z); have = math.atan2(lx, lz)
    return math.degrees((want - have + 3 * math.pi) % (2 * math.pi) - math.pi), math.hypot(gx - x, gz - z)
def aim(g, gp, target, tol=1.5):
    e0, _ = err(g, gp, target)
    g.send('R=20000,0,3'); time.sleep(0.3)
    e1, _ = err(g, gp, target)
    sign = -1 if ((e1 - e0 + 540) % 360 - 180) < 0 else 1
    for _ in range(100):
        e, d = err(g, gp, target)
        if abs(e) < tol: return e, d
        right = (e * sign) < 0
        mag = 26000 if abs(e) > 25 else (14000 if abs(e) > 6 else 9000)
        g.send('R=%d,0,%d' % (mag if right else -mag, 3 if abs(e) > 25 else 1)); time.sleep(0.12)
    return err(g, gp, target)
def nearest(g, gp):
    x, y, z = bondpos(g, gp)
    return min(guards(g), key=lambda t: math.hypot(t[0] - x, t[2] - z))[3]
