# Compare the guards on host and guest by position (copies made during play sit at other props on the guest).
# Usage: gcmp3.py <hostfolder> <guestfolder> [rounds]
import sys, os, math, time
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid
hf, gf = sys.argv[1], sys.argv[2]
h = attach(hf, find_pid(hf)); gu = attach(gf, find_pid(gf))
def guards(g):
    out = []; prop = g.u32(0x82F3038C); n = 0
    while prop and n < 600:
        if g.u8(prop) == 3:
            chr_ = g.u32(prop + 8)
            if chr_:
                pos = tuple(g.f32(prop + o) for o in (12, 16, 20))
                body = g.u8(chr_ + 15); action = g.u8(chr_ + 7)
                wr = g.u32(chr_ + 352); wl = g.u32(chr_ + 356); hat = g.u32(chr_ + 472)
                flags = g.u32(chr_ + 0x14)
                out.append(dict(prop=prop, pos=pos, body=body, action=action, guns=(1 if wr else 0) + (1 if wl else 0), hat=1 if hat else 0, hidden=1 if flags & 0x400 else 0))
        prop = g.u32(prop + 40); n += 1
    return out
def loose(g):  # weapon props lying in the world (type 4 in the active list)
    n = 0; prop = g.u32(0x82F3038C); k = 0
    types = {}
    while prop and k < 3000:
        t = g.u8(prop); types[t] = types.get(t, 0) + 1
        prop = g.u32(prop + 40); k += 1
    return types
for rnd in range(int(sys.argv[3]) if len(sys.argv) > 3 else 1):
    a, b = guards(h), guards(gu)
    unmatched = []
    used = set()
    worst = 0
    for x in a:
        best = None; bd = 1e9
        for i, y in enumerate(b):
            if i in used or y['body'] != x['body']: continue
            d = math.dist(x['pos'], y['pos'])
            if d < bd: bd, best = d, i
        if best is None or bd > 60:
            unmatched.append((hex(x['prop']), [round(v) for v in x['pos']], x['body'], x['action'], round(bd)))
        else:
            used.add(best); worst = max(worst, bd)
            y = b[best]
            if (x['guns'], x['hat'], x['hidden']) != (y['guns'], y['hat'], y['hidden']):
                unmatched.append(('kit', hex(x['prop']), hex(y['prop']), (x['guns'], x['hat'], x['hidden']), (y['guns'], y['hat'], y['hidden'])))
    extra = [hex(y['prop']) for i, y in enumerate(b) if i not in used]
    print('host %d guards, guest %d; matched within %.0f units; host-only/odd: %s; guest-only: %s' % (len(a), len(b), worst, unmatched[:8], extra[:8]), flush=True)
    print('  prop types host', loose(h), 'guest', loose(gu), flush=True)
    time.sleep(2)
