import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from q1lib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4])
def walk(x, p, par=0, dep=0, out=None):
    out = [] if out is None else out; n = 0
    while p and n < 3000:
        n += 1
        if x.u8(p) == 4:
            o = x.u32(p + 8); it = x.u8(o + 128) if o else 0
            if it in (27, 34, 47, 61): out.append('item %d model %d id %X prop %08X on %08X run %08X at %s' % (it, x.u32(o + 4) >> 16, x.u32(p + 64), p, par, x.u32(o + 100), [round(x.f32(p + 12 + 4 * k)) for k in range(3)]))
        c = x.u32(p + 36)
        if c and dep < 3: walk(x, c, p, dep + 1, out)
        p = x.u32(p + 40)
    return out
for nm, x in (('host', P.h), ('guest', P.g)):
    print(nm, 'countdown', round(x.f32(0x82F34380) / 60, 1), walk(x, x.u32(0x82F3038C)))
