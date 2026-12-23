# Walks a Bond through a level by its floor tiles (the stan data): A* over tiles, stick control by strafing, doors
# opened with A. Nav(P.h) reads the level's tiles once; Nav.go(x, player, (px, py, pz)) walks there.
import heapq, math, struct, time
from collections import Counter
from objlib import *


class Nav:
    def __init__(self, x, verbose=True, margin=34.0, reach=40, past=90):
        self.verbose, self.margin, self.reach, self.past = verbose, margin, reach, past  # wide streets: 110, 110, 220
        base = x.u32(PADS)
        self.pads = []
        for k in range(4000):
            if x.u32(base + 44 * k + 36) == 0:
                break
            self.pads.append((x.f32(base + 44 * k), x.f32(base + 44 * k + 4), x.f32(base + 44 * k + 8), x.u32(base + 44 * k + 40)))
        tiles = sorted({p[3] for p in self.pads} - {0})
        lo = tiles[0] - 0x20000
        blob = x.read(lo, tiles[-1] + 0x20000 - lo)
        self.lo, self.blob = lo, blob

        def ok(B, some):
            s = 0
            for T in some:
                for (_, _, _, L) in self.pts(T):
                    if L:
                        N = B + 8 * L
                        if lo <= N < lo + len(blob) - 160 and 3 <= self.cnt(N) <= 15 and any(B + 8 * q[3] == T for q in self.pts(N)):
                            s += 1
            return s
        some = tiles[::max(1, len(tiles) // 12)]
        cands = sorted(((ok(B, some), B) for B in range(tiles[0] - 0x1C000, tiles[0], 8)), reverse=True)
        self.base = cands[0][1]
        # level scale: the scale that puts most pads inside their tiles
        best = (0, 1.0)
        inv = [k * 0.002 for k in range(20, 6000)]
        sample = [p for p in self.pads if p[3]][::3]
        for s in inv:
            n = 0
            for p in sample[:60]:
                if self.inside(p[3], p[0] / s, p[2] / s):
                    n += 1
            if n > best[0]:
                best = (n, s)
        good = []
        for s in inv:
            n = sum(self.inside(p[3], p[0] / s, p[2] / s) for p in sample[:60])
            if n >= best[0] - 1:
                good.append(s)
        self.scale = sum(good) / len(good)
        if verbose:
            print('nav: tile base %08X (%d links), scale %.4f (%d of %d pads; %.3f-%.3f)' % (
                self.base, cands[0][0], self.scale, best[0], len(sample[:60]), good[0], good[-1]))
        self.blocked = Counter()
        self.cache = {}

    def cnt(self, t):
        return self.blob[t - self.lo + 6] >> 4

    def pts(self, t):
        o = t - self.lo + 8
        return [struct.unpack_from('>hhhH', self.blob, o + 8 * i) for i in range(self.cnt(t))]

    def inside(self, t, x, z, slack=0):
        q = self.pts(t)
        s = 0
        for i in range(len(q)):
            a, b = q[i], q[(i + 1) % len(q)]
            c = (b[0] - a[0]) * (z - a[2]) - (b[2] - a[2]) * (x - a[0])
            if abs(c) <= slack:
                continue
            if s == 0:
                s = 1 if c > 0 else -1
            elif (c > 0) != (s > 0):
                return False
        return True

    def edges(self, t):
        """[(neighbour tile, a, b)] in world units"""
        if t in self.cache:
            return self.cache[t]
        q, S, out = self.pts(t), self.scale, []
        for i in range(len(q)):
            L = q[i][3]
            if L:
                N = self.base + 8 * L
                if self.lo <= N < self.lo + len(self.blob) - 160:
                    a, b = q[i], q[(i + 1) % len(q)]
                    out.append((N, (a[0] * S, a[1] * S, a[2] * S), (b[0] * S, b[1] * S, b[2] * S)))
        self.cache[t] = out
        return out

    def tile_at(self, px, py, pz):
        """The tile under a world point: the nearest pad's tile, then a flood fill until one holds the point."""
        S = self.scale
        near = sorted((p for p in self.pads if p[3]), key=lambda p: math.hypot(p[0] - px, p[2] - pz) + 2 * abs(p[1] - py))[:12]
        for p in near:
            if self.inside(p[3], px / S, pz / S, 2) and abs(p[1] - py) < 250:
                return p[3]
        for p in near[:6]:
            seen, todo = {p[3]}, [p[3]]
            while todo and len(seen) < 1500:
                t = todo.pop(0)
                if self.inside(t, px / S, pz / S, 2):
                    ys = [q[1] * S for q in self.pts(t)]
                    if min(ys) - 300 < py < max(ys) + 300:
                        return t
                for n, _, _ in self.edges(t):
                    if n not in seen:
                        seen.add(n)
                        todo.append(n)
        return None

    def bond_tile(self, x, i):
        return x.u32(x.u32(player(x, i) + 428) + 24)

    def plan(self, start_tile, spos, goal_tile, gpos, minw=30):
        """Portal points from spos to gpos. minw: narrowest edge (world units) to pass"""
        heap, best = [(0, 0, start_tile, spos, None)], {}
        n = 0
        while heap:
            f, c, t, pos, back = heapq.heappop(heap)
            if t in best:
                continue
            best[t] = (pos, back)
            if t == goal_tile:
                path = [gpos]
                while t is not None:
                    pos, back = best[t]
                    path.append(pos)
                    t = back
                return path[::-1]
            n += 1
            for N, a, b in self.edges(t):
                if N in best:
                    continue
                w = math.hypot(b[0] - a[0], b[2] - a[2])
                if w < minw:
                    continue
                # nearest point of the edge to the straight line, kept off its ends
                m = min(0.5, self.margin / w)  # lane 3: further from corners (was 34)
                bestp = None
                for k in (m, 0.3, 0.5, 0.7, 1 - m):
                    k = min(max(k, m), 1 - m)
                    q = tuple(a[j] + (b[j] - a[j]) * k for j in range(3))
                    d = math.dist(pos, q) + math.hypot(q[0] - gpos[0], q[2] - gpos[2])
                    if bestp is None or d < bestp[0]:
                        bestp = (d, q)
                q = bestp[1]
                c2 = c + math.dist(pos, q) + 400 * self.blocked[(t, N)] + (40 if w < 60 else 0)
                heapq.heappush(heap, (c2 + math.hypot(q[0] - gpos[0], q[2] - gpos[2]), c2, N, q, t))
        return None

    # ---- walking
    def step(self, x, i, tx, tz, frames=16, face=None):
        """One stick push toward (tx, tz); also turns toward the way it goes"""
        bx, _, bz = bondpos(x, i)
        dx, dz = tx - bx, tz - bz
        d = math.hypot(dx, dz) or 1
        y0 = yaw(x, i)
        yw = math.radians(y0)
        fwd = (-math.sin(yw) * dx + math.cos(yw) * dz) / d
        right = (-math.cos(yw) * dx - math.sin(yw) * dz) / d
        k = 32767 if d > 60 else 20000
        rx = 0
        if d > 60:
            e = (yaw_to(bx, bz, tx, tz) - y0 + 540) % 360 - 180
            if abs(e) > 8:
                rx = int(math.copysign(22000 if abs(e) > 25 else 16000, e))
        drive(x, frames, lx=int(right * k), ly=int(fwd * k), rx=rx, lead=0)
        return d

    def go(self, x, i, goal, near=45, secs=90, open_doors=True, stop=None):
        """Walk player i of copy x to goal (x, y, z). True when within `near`."""
        gt = self.tile_at(*goal)
        if gt is None:
            print('   nav: no tile at', [round(v) for v in goal])
            return False
        x.send('FARM')
        t0, tries = time.time(), 0
        while time.time() - t0 < secs and tries < 12:
            b = bondpos(x, i)
            st = self.bond_tile(x, i)
            path = self.plan(st, b, gt, goal) or self.plan(st, b, gt, goal, minw=5)
            if not path:
                print('   nav: no path from', [round(v) for v in b], 'to', [round(v) for v in goal])
                return False
            tries += 1
            r = self.follow(x, i, path, near, t0 + secs, open_doors, stop)
            if r in ('there', 'stop'):
                drive(x, 2, lead=0)
                return True
        b = bondpos(x, i)
        print('   nav: gave up at', [round(v) for v in b], 'for', [round(v) for v in goal], 'after %d plans' % tries)
        return False

    def follow(self, x, i, path, near, until, open_doors, stop):
        k, stuck, lastp, lastt, lastk, kt = 1, 0, bondpos(x, i), time.time(), 1, time.time()
        while time.time() < until:
            if stop and stop():
                return 'stop'
            b = bondpos(x, i)
            if math.hypot(path[-1][0] - b[0], path[-1][2] - b[2]) < near and k >= len(path) - 3:
                return 'there'
            while k < len(path) - 1 and math.hypot(path[k][0] - b[0], path[k][2] - b[2]) < self.reach:
                k += 1
            if k < len(path) - 1:  # past this one already
                ax, az = path[k][0] - b[0], path[k][2] - b[2]
                nx, nz = path[k + 1][0] - path[k][0], path[k + 1][2] - path[k][2]
                if ax * nx + az * nz < 0 and math.hypot(ax, az) < self.past:
                    k += 1
            self.step(x, i, path[k][0], path[k][2])
            time.sleep(0.08)
            if time.time() - lastt > 0.8:
                nb = bondpos(x, i)
                slow = math.hypot(nb[0] - lastp[0], nb[2] - lastp[2]) < 30
                if k != lastk:
                    lastk, kt = k, time.time()
                if slow or time.time() - kt > 6:
                    stuck += 1
                    if self.verbose:
                        print('     nav: held up at', [round(v) for v in nb], 'going to', [round(v) for v in path[k]], k, len(path), 'stuck', stuck, flush=True)
                    if open_doors and stuck in (1, 2, 4):  # a door in the way: face the path and use it
                        turn(x, i, yaw_to(nb[0], nb[2], path[k][0], path[k][2]), 6)
                        tilt(x, i, -3, 6)
                        x.send('A')
                        time.sleep(1.0)
                    elif stuck == 3 or stuck == 5:
                        drive(x, 14, lx=32767 if stuck == 3 else -32767, ly=-9000, lead=0)
                        time.sleep(0.4)
                    elif stuck > 6:
                        lastk = -1
                        st = self.bond_tile(x, i)
                        for N, a, c in self.edges(st):
                            m = tuple((a[j] + c[j]) / 2 for j in range(3))
                            if math.hypot(m[0] - path[k][0], m[2] - path[k][2]) < 200:
                                self.blocked[(st, N)] += 1
                        return 'stuck'
                else:
                    stuck = 0
                lastp, lastt = nb, time.time()
        return 'time'


def drive(x, frames, lx=0, ly=0, rx=0, ry=0, buttons=0, lt=0, rt=0, lead=8):
    """Both sticks for `frames` level frames (test pipe FIN; send FARM once first)"""
    x.send('FIN=%d,%d,%x,%d,%d,%d,%d,%d,%d' % (x.u32(0x82F1E71C) + lead, frames + (0 if lead else 6), buttons, lx, ly, rx, ry, lt, rt))


RATES = ((32767, 3.5), (28000, 2.35), (22000, 1.23), (16000, 0.47), (12000, 0.17))


def _servo(x, get, want, axis, tol, wrap):
    e = 0
    for _ in range(14):
        e = want - get()
        if wrap:
            e = (e + 540) % 360 - 180
        if abs(e) <= tol:
            return True
        for v, r in RATES:
            n = abs(e) / r
            if n >= 4 or v == 12000:
                break
        n = max(1, min(60, int(round(n))))
        drive(x, n, **{axis: int(math.copysign(v, e))})
        time.sleep((n + 8) / 60.0 + 0.17)
    return abs(e) <= tol * 2


def turn(x, i, want, tol=1.0):
    return _servo(x, lambda: yaw(x, i), want, 'rx', tol, True)


def tilt(x, i, want, tol=0.8):
    return _servo(x, lambda: pitch(x, i), max(-85, min(85, want)), 'ry', tol, False)


def face(x, i, pos, up=0.0, tol=1.0):
    """Look at a point (x, y, z) from the Bond's eye"""
    x.send('FARM')
    for _ in range(2):
        ex, ey, ez = eye(x, i)
        a = turn(x, i, yaw_to(ex, ez, pos[0], pos[2]), tol)
        b = tilt(x, i, math.degrees(math.atan2(pos[1] - ey, math.hypot(pos[0] - ex, pos[2] - ez))) + up, tol)
    return a and b


def press(x, word='A', wait=1.0):
    x.send(word)
    time.sleep(wait)


def shoot(x, n=1, gap=0.5):
    """n single shots"""
    for _ in range(n):
        x.send('FIRE=1')
        time.sleep(gap)
