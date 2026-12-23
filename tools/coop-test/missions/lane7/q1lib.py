# Lane 1 helpers on top of objlib/natlib: props, doors, keys, use/shoot by the guest or the host.
import math, os, sys, time, subprocess, re, glob
from objlib import *
from natlib import *

CAM = 0x82F1F920
MATCH = 0x830878DC
MENU = 0x8272B35C
ONAME = {1: 'door', 2: 'doorscale', 3: 'prop', 4: 'key', 5: 'alarm', 6: 'cctv', 7: 'magazine', 8: 'weapon', 9: 'guard',
         10: 'monitor', 11: 'multimon', 13: 'autogun', 17: 'hat', 20: 'ammobox', 21: 'armour', 36: 'gas', 39: 'vehicle',
         40: 'aircraft', 42: 'glass', 43: 'safe', 45: 'tank', 47: 'tinted'}


def s16(v):
    return v - 65536 if v >= 32768 else v


def props(x, objtype=None):
    """[(prop, proptype, obj, objtype, model, (x,y,z))] of the active list, objects only"""
    out, p, n = [], x.u32(PROPS), 0
    while p and n < 4000:
        t = x.u8(p)
        if t in (1, 2, 4):
            o = x.u32(p + 8)
            if o:
                ot = x.u8(o + 3)
                if objtype is None or ot == objtype:
                    out.append((p, t, o, ot, x.u32(o + 4) >> 16, (x.f32(p + 12), x.f32(p + 16), x.f32(p + 20))))
        p = x.u32(p + 40)
        n += 1
    return out


def near(x, pos, r=500, objtype=None, dy=400):
    out = []
    for q in props(x, objtype):
        d = math.hypot(q[5][0] - pos[0], q[5][2] - pos[2])
        if d <= r and abs(q[5][1] - pos[1]) <= dy:
            out.append((round(d),) + q)
    return sorted(out)


def pr(rows, x=None):
    for r in rows:
        d, p, t, o, ot, m, pos = r
        extra = ''
        if x is not None and ot == 1:
            extra = ' lock %08X state %d open %.2f' % (x.u32(o + 0x9C), x.u8(o + 0xBC), x.f32(o + 0xB4))
        if x is not None and ot == 4:
            extra = ' keyflags %X' % x.u32(o + 0x80)
        print('  %5d %-8s model %3d obj %08X prop %08X at %s flags %08X %08X st %02X rt %08X%s' % (
            d, ONAME.get(ot, ot), m, o, p, tuple(round(v) for v in pos),
            x.u32(o + 8) if x else 0, x.u32(o + 12) if x else 0, x.u8(o + 2) if x else 0, x.u32(o + 100) if x else 0, extra))


def room_of_pad(x, k):
    t = x.u32(x.u32(PADS) + 44 * k + 40)
    return x.u8(t + 3) if t else None


def fire(x, n=1, gap=0.8):
    for _ in range(n):
        x.send('FIRE=2')
        time.sleep(gap)


def head_to(x, i, pos):
    b = bondpos(x, i)
    return turn_fine(x, i, yaw_to(b[0], b[2], pos[0], pos[2]))


def turn_fine(x, i, want, tol=1.5):
    for _ in range(50):
        e = (want - yaw(x, i) + 540) % 360 - 180
        if abs(e) < tol:
            return True
        mag = 22000 if abs(e) > 25 else (13000 if abs(e) > 6 else 10500)
        x.send('R=%d,0,%d' % (mag if e > 0 else -mag, 3 if abs(e) > 25 else 1))
        time.sleep(0.16)
    return False


def look_at(x, i, pos, up=0.0):
    head_to(x, i, pos)
    return aim_up(x, i, pos, up)


def use(x, i, pos, tries=1):
    look_at(x, i, pos)
    for _ in range(tries):
        x.send('A')
        time.sleep(1.0)


def flags(P):
    return '%08X/%08X' % (P.h.u32(STAGE_FLAGS), P.g.u32(STAGE_FLAGS))


def state(P):
    return 'cam %d/%d match %d/%d menu %d/%d flags %s' % (
        P.h.u32(CAM), P.g.u32(CAM), P.h.u32(MATCH), P.g.u32(MATCH), P.h.u32(MENU), P.g.u32(MENU), flags(P))


def newest_log(P, folder):
    return sorted(glob.glob(P.M + folder + '/logs/*.log'), key=os.path.getmtime)[-1]


def capture(P, name):
    for x in (P.h, P.g):
        x.send('CAPTURE=' + name)
    time.sleep(1.0)


def cap_png(P, name, out):
    """CAPTURE on both, side by side into <out>/<name>.png"""
    from PIL import Image
    capture(P, name)
    time.sleep(1.0)
    ims = []
    for f in ('COOPA', 'COOPB'):
        q = P.M + f + '/screenshots/' + name + '.bmp'
        if os.path.exists(q):
            ims.append(Image.open(q).convert('RGB').resize((960, 540)))
    if ims:
        im = Image.new('RGB', (960 * len(ims), 540))
        for k, a in enumerate(ims):
            im.paste(a, (960 * k, 0))
        im.save(os.path.join(out, name + '.png'))


def grep(P, folder, pat, n=10):
    rx = re.compile(pat)
    return [l.rstrip() for l in open(newest_log(P, folder), encoding='utf-8', errors='replace') if rx.search(l) and 'GECOOP net:' not in l][-n:]


def held(x, i):
    return x.u32(player(x, i) + 2344)


def inv(P, folder='COOPB'):
    x = P.g if folder == 'COOPB' else P.h
    x.send('CVAR=ge_coop_test_inventory=true')
    time.sleep(1.0)
    return [l.split('test: ')[-1] for l in grep(P, folder, 'test: player . .(here|remote).*carries', 2)]


def path_walk(x, i, pads, near=60, verbose=True):
    """Walk through a list of pads"""
    for k in pads:
        px, _, pz = pad_pos(x, k)
        ok = walk_to(x, i, px, pz, near=near, steps=60)
        if verbose:
            b = bondpos(x, i)
            print('   walk to pad %d: %s now (%d,%d,%d)' % (k, ok, *b))
        if not ok:
            return False
    return True


def wait(fn, secs, step=0.5):
    t0 = time.time()
    while time.time() - t0 < secs:
        if fn():
            return time.time() - t0
        time.sleep(step)
    return None


def finish(P, R, tag, secs=90, press=45):
    """Follow the ending: camera, match state, menus; pictures at each change and every 1.5 s of the script's camera (mode 7).
    Presses A on the guest once after `press` seconds of nothing (0: never)."""
    last, t0, shots, pressed, lastshot = None, time.time(), 0, False, 0
    while time.time() - t0 < secs:
        s = state(P)
        now = time.time()
        if s != last or (7 in (P.h.u32(CAM), P.g.u32(CAM)) and P.h.u32(MENU) == 12 and now - lastshot > 1.5):
            if s != last:
                print('  %5.1f %s   picture end%02d' % (now - t0, s, shots), flush=True)
            last = s
            lastshot = now
            P.shot('end%02d' % shots)
            shots += 1
        if P.h.u32(MENU) in (13, 14) and P.g.u32(MENU) in (13, 14):
            time.sleep(2)
            P.shot('debrief')
            print('  both at the debrief')
            break
        if press and not pressed and now - t0 > press:
            print('  %5.1f A pressed on the guest' % (now - t0))
            P.g.send('A')
            pressed = True
        time.sleep(0.3)
    print('host :', P.log_lines('COOPA', 'mission over', 1), P.log_lines('COOPA', 'ended the level', 1))
    print('guest:', P.log_lines('COOPB', "level's end asked", 1), P.log_lines('COOPB', 'mission over', 1))


from nav import *


def chr_act(x, c):
    return x.u8(c + 7)


def kill(x, i, target, secs=30, dy=30, verbose=True):
    """Shoot a chr (prop, chr, pos, act) with real shots until it is dying. target: a chrs() row"""
    prop, c = target[0], target[1]
    t0, n = time.time(), 0
    while time.time() - t0 < secs:
        if x.u8(prop) != 3 or x.u32(prop + 8) != c or x.u8(c + 7) in (4, 5):
            if verbose:
                print('   chr %08X down after %d shots, %.1f s' % (c, n, time.time() - t0))
            return True
        pos = (x.f32(prop + 12), x.f32(prop + 16) + dy, x.f32(prop + 20))
        face(x, i, pos, tol=1.2)
        x.send('FIRE=1')
        n += 1
        time.sleep(0.45)
    print('   chr not killed in %d s, act %d, %d shots' % (secs, x.u8(c + 7), n))
    return False


def chr_num(x, num):
    """The chr with this setup number"""
    for q in chrs(x):
        if (x.u32(q[1]) >> 16) == num:
            return q
    return None


KIA = 0x82F60FD4  # "a Bond was killed" (the debrief's KILLED IN ACTION)
PDATA = 0x82F1FAB0  # the players' statistics, 112 bytes each: +0 shots, +4.. hits, +28 kills


def compare(P, what=''):
    """Differences between the two PCs: chrs (number, act, place), objects present/destroyed, doors"""
    time.sleep(0.6)
    out = []
    ch = {q[0]: q for q in chrs(P.h)}
    cg = {q[0]: q for q in chrs(P.g)}
    for k in sorted(set(ch) ^ set(cg)):
        q = (ch if k in ch else cg)[k]
        x = P.h if k in ch else P.g
        out.append('chr %08X num %d body %d act %d only on the %s' % (k, x.u32(q[1]) >> 16, x.u8(q[1] + 15), q[3], 'host' if k in ch else 'guest'))
    for k in set(ch) & set(cg):
        d = math.dist(ch[k][2], cg[k][2])
        if d > 150:
            out.append('chr %08X num %d %d apart (host %s guest %s)' % (k, P.h.u32(ch[k][1]) >> 16, d, [round(v) for v in ch[k][2]], [round(v) for v in cg[k][2]]))
    oh = {q[0]: q for q in props(P.h)}
    og = {q[0]: q for q in props(P.g)}
    for k in sorted(set(oh) ^ set(og)):
        q = (oh if k in oh else og)[k]
        out.append('object %s model %d prop %08X at %s only on the %s' % (ONAME.get(q[3], q[3]), q[4], k, [round(v) for v in q[5]], 'host' if k in oh else 'guest'))
    for k in set(oh) & set(og):
        a, b = oh[k], og[k]
        if a[2] != b[2]:
            out.append('prop %08X holds different objects' % k)
            continue
        if destroyed(P.h, a[2]) != destroyed(P.g, b[2]):
            out.append('object %s model %d at %s destroyed: host %s guest %s' % (ONAME.get(a[3], a[3]), a[4], [round(v) for v in a[5]], destroyed(P.h, a[2]), destroyed(P.g, b[2])))
        if a[3] == 1 and abs(P.h.f32(a[2] + 0xB4) - P.g.f32(b[2] + 0xB4)) > 3:
            out.append('door model %d at %s open: host %.2f guest %.2f' % (a[4], [round(v) for v in a[5]], P.h.f32(a[2] + 0xB4), P.g.f32(b[2] + 0xB4)))
        if a[1] == 1 and math.dist(a[5], b[5]) > 60:
            out.append('object %s model %d %d apart: host %s guest %s' % (ONAME.get(a[3], a[3]), a[4], math.dist(a[5], b[5]), [round(v) for v in a[5]], [round(v) for v in b[5]]))
    print('   compare %s: %d differences' % (what, len(out)))
    for l in out[:25]:
        print('     ', l)
    return out


def stats(P):
    for i in (0, 1):
        print('   player %d: shots/hits/kills host %s guest %s' % (i, [P.h.u32(PDATA + 112 * i + 4 * k) for k in range(8)], [P.g.u32(PDATA + 112 * i + 4 * k) for k in range(8)]))


def die_and_respawn(P, i, who='guest', secs=60):
    """This PC's Bond is killed for real, then comes back with START. Returns the seconds until it was up again."""
    x = P.g if who == 'guest' else P.h
    folder = 'COOPB' if who == 'guest' else 'COOPA'
    x.send('CVAR=ge_coop_test_god=false')
    time.sleep(0.5)
    x.send('HARM=2')
    t0 = time.time()
    time.sleep(3)
    while time.time() - t0 < secs:
        if x.u32(player(x, i) + 480) == 0:
            break
        x.send('START')
        time.sleep(1.2)
    x.send('CVAR=ge_coop_test_god=true')
    r = time.time() - t0
    time.sleep(1)
    print('   %s down and up again after %.0f s at %s: %s' % (who, r, [round(v) for v in bondpos(x, i)], inv(P, folder)[-1:]))
    return r


def door_line(x, q):
    return 'model %d state %d open %.2f' % (x.u32(q[2] + 4) >> 16, x.u8(q[2] + 0xBC), x.f32(q[2] + 0xB4))


def boot(P):
    for x in (P.h, P.g):
        x.send('FARM')
    P.g.send('CVAR=ge_coop_test_list_tags=100')
    t0 = time.time()
    while time.time() - t0 < 150 and not (P.h.u32(CAM) == 4 and P.g.u32(CAM) == 4):
        time.sleep(0.5)
    time.sleep(1.5)
