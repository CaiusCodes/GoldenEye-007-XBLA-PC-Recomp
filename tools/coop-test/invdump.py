# Inventory of every player as each running copy sees it (player+4744: a ring of 20-byte entries,
# +0 type 1 weapon / 2 prop / 3 dual, +4 weapon number or prop, +12 next).
# Usage: invdump.py <label> [folders...]   (default COOPA COOPB)
import sys, os
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players

M = os.environ.get('GE_COOP_TEST_DIR', os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'mp-test'))).replace('\\', '/') + '/'


def inventory(g, p):
    out = []
    head = g.u32(p + 4744)
    e, n = head, 0
    while e and n < 100:
        t = g.u32(e)
        v = g.u32(e + 4)
        if t == 1:
            out.append('w%d' % v)
        elif t == 2:
            obj = g.u32(v + 8) if v else 0
            out.append('p%08X(t%d)' % (v, g.u8(obj + 3) if obj else -1))
        elif t == 3:
            out.append('d%d/%d' % (v, g.u32(e + 8)))
        else:
            out.append('?%d' % t)
        e = g.u32(e + 12)
        n += 1
        if e == head:
            break
    return out


if __name__ == '__main__':
    label = sys.argv[1]
    for f in (sys.argv[2:] or ['COOPA', 'COOPB']):
        g = attach(M + f, find_pid(M + f))
        for i, p in enumerate(players(g)):
            if p:
                print(label, f, 'player', i, 'dead', g.s32(p + 480), 'health %.2f' % g.f32(p + 484), inventory(g, p))
