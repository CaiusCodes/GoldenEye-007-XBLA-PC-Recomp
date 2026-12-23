# fadew.py <tools> <M> <out>: read only. Cradle: Trevelyan's last seconds (host's memory) and, in the closing scene, each player's screen tint (player+1272..) on both PCs.
import sys,time; sys.path.insert(0, sys.argv[1])
from objlib import *; from natlib import *
P = Pair(sys.argv[2], sys.argv[2], 'fadew'); out = open(sys.argv[3], 'w'); t0 = time.time(); last = [None, None]
def w(*a): print(time.strftime('%H:%M:%S') + ('%.2f' % (time.time() % 1))[1:], *a, file=out, flush=True)
def pp(x, i):
    try: return tuple(round(v) for v in bpos(x, i))
    except TypeError: return None
def tint(x, i):
    p = player(x, i)
    return None if not p else (x.u32(p + 1272), x.u32(p + 1276), x.u32(p + 1280), round(x.f32(p + 1284) or 0, 2), x.u32(p + 1288))
def trev():
    pl = P.h.u32(0x82F3038C); n = 0
    while pl and n < 600:
        n += 1
        if P.h.u8(pl) == 3:
            c = P.h.u32(pl + 8)
            if c and P.h.u32(c) >> 16 == 0:
                return (tuple(round(P.h.f32(pl + 12 + 4 * k)) for k in range(3)), 'act', P.h.u8(c + 7), 'dmg', round(P.h.f32(c + 0xFC), 1), 'list %08X' % P.h.u32(c + 0x104))
        pl = P.h.u32(pl + 40)
while time.time() - t0 < 420:
    try:
        cams = (P.h.u32(0x82F1F920), P.g.u32(0x82F1F920)); q = trev()
        if q and q[0][1] < -1900 or (last[0] and not q):
            r = ('TREV', q, 'Bonds', pp(P.h, 0), pp(P.h, 1), 'dead', P.h.u32(player(P.h, 0) + 480), P.h.u32(player(P.h, 1) + 480))
            if r != last[0]: w(*r)
            last[0] = r if q else None
        if 7 in cams:
            r = ('cam', cams, 'cur', P.h.u32(0x82F1FC70), P.g.u32(0x82F1FC70), 'host tint', tint(P.h, 0), tint(P.h, 1), 'guest tint', tint(P.g, 0), tint(P.g, 1))
            if r != last[1]: w(*r); last[1] = r
    except (TypeError, IndexError): pass
    time.sleep(.03)
