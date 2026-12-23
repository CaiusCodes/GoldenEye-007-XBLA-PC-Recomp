import math
# b2lib.py: helpers for doors, carried things and picking up (Bunker 2 and on)
from l2 import *


def doorst(x, d):
    """(open fraction, mode: 0 still 1 opening 2 closing 3 waiting?)"""
    return round(x.f32(d + 0xB4), 2), x.u8(d + 0xBC)


def carried(x):
    """Every object a chr carries: (chr num, body, prop, obj, type, item or key bytes)"""
    out = []
    q, n = x.u32(PROPS), 0
    while q and n < 4000:
        if x.u8(q) == 3:
            c = x.u32(q + 8); k = x.u32(q + 36); m = 0
            while k and m < 30:
                if x.u8(k) in (1, 4) and x.u32(k + 8):
                    o = x.u32(k + 8); out.append((x.u16(c) if hasattr(x, 'u16') else x.u32(c) >> 16, x.u8(c + 15), k, o, x.u8(o + 3), x.read(o + 128, 4).hex()))
                k = x.u32(k + 40); m += 1
        q = x.u32(q + 40); n += 1
    return out


def chrnum(x, c):
    return x.u32(c) >> 16


def by_num(x, n):
    for c in chrs(x):
        if chrnum(x, c[1]) == n:
            return c
    return None


def go(x, i, X, Z, near=40, steps=60):
    for k in range(3):
        walk_to(x, i, X, Z, near=near, steps=steps)
        last = None
        for _ in range(12):           # stick commands still queued (a busy PC) carry the Bond on: wait until it stands
            b = bpos(x, i)
            if last and math.hypot(b[0] - last[0], b[2] - last[2]) < 1:
                break
            last = b
            time.sleep(0.12)
        if math.hypot(b[0] - X, b[2] - Z) < near * 1.5:
            return True, [round(v) for v in b]
    return False, [round(v) for v in b]


def use_door(P, x, i, d, X, Z, near=60):
    """Walk to (X, Z), face the door object d, press A; the door's state on both PCs"""
    ok, at = go(x, i, X, Z, near)
    p = P.h.u32(d + 16); look_at(x, i, (x.f32(p + 12), bpos(x, i)[1], x.f32(p + 20)))
    x.send('A'); time.sleep(1.2)
    return ok, at, doorst(P.h, d), doorst(P.g, d)


import objlib


def turn_fast(x, i, want, tol=3.0):
    """Turn to heading `want`: proportional (3.5 degrees a poll at full stick, 0.95 at 20000)."""
    for _ in range(25):
        e = (want - yaw(x, i) + 540) % 360 - 180
        if abs(e) < tol:
            return True
        if abs(e) > 15:
            n, m = max(1, int(abs(e) / 3.7)), 32767
        else:
            n, m = max(1, int(abs(e) / 0.95)), 20000
        x.send('R=%d,0,%d' % (m if e > 0 else -m, n))
        last = None
        time.sleep(0.12 + n / 50.0)
        for _k in range(10):          # let it settle (a busy PC is late)
            y = yaw(x, i)
            if y == last:
                break
            last = y
            time.sleep(0.05)
    return False


objlib.turn_to = turn_fast
turn_to = turn_fast
import l2
l2.turn_to = turn_fast


def fight(P, x, i, num, secs=60, near=110, fire='FIRE=2', shotrange=0):
    """Close on guard `num` and punch (or shoot from shotrange) until the host says it is dead."""
    t0 = time.time()
    while time.time() - t0 < secs:
        c = by_num(P.h, num)
        if c is None or c[3] in (4, 5):
            return True
        d = d2(c[2], bpos(x, i))
        if d > (shotrange or near):
            walk_to(x, i, c[2][0], c[2][2], near=(shotrange or near) * 0.8, steps=4)
            continue
        if shotrange:
            look_at(x, i, (c[2][0], c[2][1] + 60, c[2][2]))
        else:
            bx, _, bz = bpos(x, i); turn_to(x, i, yaw_to(bx, bz, c[2][0], c[2][2]), tol=8)
        x.send(fire); time.sleep(0.7)
    return False


def ground_items(x, types=(3, 4, 8, 7, 21)):
    """Things lying about (dropped or placed) that a Bond could pick up"""
    return [r for r in props(x, types) if r[4] != (0.0, 0.0, 0.0)]


def ammo(x, i, n=150, kinds=range(1, 5)):
    """Test shortcut: bullets for this copy's Bond (ammo kinds 1-4 = pistol, submachine gun, rifle, shotgun...)"""
    from poke import Poker
    k = Poker(x); p = player(x, i)
    for a in kinds:
        k.w32(p + 4580 + 4 * a, n)


def gun_kill(P, x, i, num, secs=60, item=8, burst='FIRE=20', maxd=260):
    """Shoot guard `num` on the host's map from a pad near it, until the host says it is dying."""
    t0 = time.time(); n = 0
    while time.time() - t0 < secs:
        c = by_num(P.h, num)
        if c is None or c[3] in (4, 5):
            time.sleep(2.5); c = by_num(P.h, num)
            return True, c and [round(v) for v in c[2]]
        if n % 6 == 0 or d2(c[2], bpos(x, i)) > maxd * 2:
            ks = pads_near(x, c[2][0], c[2][2], 60, 1500, y=c[2][1], dy=150)
            if ks:
                warp(x, ks[(n // 6) % len(ks)][1], face=(c[2][0], c[2][2]))
            c = by_num(P.h, num) or c
        if weapon(x, i) != item:
            hold(x, i, item, 'Y')
        look_at(x, i, (c[2][0], c[2][1] + 50, c[2][2])); x.send(burst); time.sleep(0.7); n += 1
    return False, None


def pick_up(P, x, i, prop, wait=1.2):
    """Go to where the prop lies on this PC (warp near, then walk over it)."""
    X, Y, Z = (x.f32(prop + 12 + 4 * k) for k in range(3))
    for r in pads_near(x, X, Z, 0, 1200, y=Y, dy=250)[:4]:
        warp(x, r[1], face=(X, Z)); walk_to(x, i, X, Z, near=15, steps=20); time.sleep(wait)
        a = inv(P)[i]
        if '%08X' % prop in a.get(i, ('', ''))[1]:
            return True
    return False


def clear(P, x, i, r=700, secs=45, keep=(), item=8):
    """Shoot every living guard within r of this copy's Bond (never the bodies in keep)."""
    t0 = time.time(); n = 0
    while time.time() - t0 < secs:
        b = bpos(x, i)
        l = sorted((d2(c[2], b), c) for c in chrs(P.h) if c[3] not in (4, 5) and x.u8(c[1] + 15) not in keep and abs(c[2][1] - b[1]) < 200)
        l = [c for c in l if c[0] < r]
        if not l:
            return n
        if weapon(x, i) != item:
            hold(x, i, item, 'Y')
        c = l[n % min(3, len(l))][1]
        look_at(x, i, (c[2][0], c[2][1] + 50, c[2][2])); x.send('FIRE=20'); time.sleep(0.6); n += 1
    return -n


def get_gun(P, x, i, item=8):
    """Pick up a dropped gun of kind `item` lying about (warp near, walk over it)."""
    for r in ground_items(x, (8,)):
        if x.u8(r[2] + 128) == item and r[4][1] > -200:
            pick_up(P, x, i, r[0], .6)
            if 'w%d ' % item in str(inv(P)[i].get(i, '')):
                return True
    return False


def pad_room(x, k):
    """Room number of the floor tile under pad k"""
    s = x.u32(x.u32(objlib.PADS) + 44 * k + 40)
    return x.read(s, 4)[3] if s else None


def walk_out(P, x, i, pad, tag_shot='end', secs=60):
    """Walk into the exit room (the room of `pad`) from the nearest pad outside it, and watch the end on both PCs:
    camera mode, menu, match state; pictures when the camera changes and every 2 s after."""
    r = pad_room(x, pad); a = objlib.pad_pos(x, pad)
    outs = [q for q in pads_near(x, a[0], a[2], 0, 9000) if pad_room(x, q[1]) != r]
    print('exit room %02X; from pad' % r, outs[0][1], 'distance', round(outs[0][0]))
    for q in outs[:3]:
        warp(x, q[1], face=(a[0], a[2]))
        t0 = time.time()
        while time.time() - t0 < 15:
            if P.h.u32(0x82F1F920) != 4 or P.g.u32(0x82F1F920) != 4 or P.h.u32(0x830878DC) >= 8:
                break
            b = bpos(x, i); turn_to(x, i, yaw_to(b[0], b[2], a[0], a[2]), tol=8); x.send('L=0,32767,12'); time.sleep(.25)
            if len(sys.argv) > 99: break
        else:
            print('  not in from pad', q[1], [round(v) for v in bpos(x, i)]); continue
        break
    return watch_end(P, tag_shot, secs)


def watch_end(P, tag_shot='end', secs=60):
    """The end on both PCs: camera mode, menu, match state; pictures when they change and every 1.5 s."""
    t0 = time.time(); last = None; n = 0; shot = 0
    while time.time() - t0 < secs:
        s = (P.h.u32(0x82F1F920), P.g.u32(0x82F1F920), P.h.u32(0x8272B35C), P.g.u32(0x8272B35C), P.h.u32(0x830878DC), P.g.u32(0x830878DC))
        if s != last:
            print('  %5.1f s camera %s %s menu %s %s state %s %s' % ((time.time() - t0,) + s), flush=True)
        if (s != last or time.time() - shot > 1.5) and n < 14:
            P.shot('%s%d' % (tag_shot, n)); n += 1; shot = time.time()
        last = s
        if s[2] in (13, 14) and s[3] in (13, 14):
            break
        time.sleep(.1)
    time.sleep(1.5); P.shot('report'); print('status', status(P), 'pictures', n)
    return n
