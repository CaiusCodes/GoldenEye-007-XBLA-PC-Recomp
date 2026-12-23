# Co-op online: drone guns, cameras, monitors and gas tanks broken by one PC are out of order on every PC.
# Usage: python -I broken.py <mp-test dir> [how many of each type]
# In a running 2-copy match (coopn.sh). Each object is damaged (test cvar ge_coop_test_obj)
# on the host or, every second one, on the guest; then its record is compared on both PCs.
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import objlib
from objlib import Pair

TYPES = {13: 'drone gun', 6: 'camera', 10: 'monitor', 11: 'monitors', 36: 'gas tank', 20: 'ammo crate'}
GAS = 0x82F34360  # set when the gas starts


def objects(g):
    prop = g.u32(objlib.PROPS)
    out = {}
    while prop and len(out) < 4000:
        if g.u8(prop) == 1:
            o = g.u32(prop + 8)
            if o and g.u8(o + 3) in TYPES:
                out[prop] = o
        prop = g.u32(prop + 40)
    return out


def state(g, o, t):
    s = {'broken': g.u8(o + 2) >> 7}
    if t in (13, 6):
        s['off'] = g.u32(o + 8) >> 28 & 1
    if t in (10, 11):
        s['screens'] = [hex(g.u32(o + 128 + 116 * i)) for i in range(4 if t == 11 else 1)]
    if t == 36:
        s['gas'] = g.u32(GAS)
    return s


def main():
    pair = Pair(sys.argv[1], None, 'broken')
    h, c = pair.h, pair.g
    many = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    both = objects(h)
    count = {}
    bad = n = 0
    for prop, o in sorted(both.items()):
        t = h.u8(o + 3)
        if count.get(t, 0) >= many or prop not in objects(c) or h.u8(o + 2) & 0x80:
            continue
        count[t] = count.get(t, 0) + 1
        by = count[t] % 2 == 0  # the guest breaks every second one
        g = c if by else h
        g.send('CVAR=ge_coop_test_obj=%d' % (prop - 0x82000000))
        time.sleep(1.5)
        a, b = state(h, o, t), state(c, c.u32(prop + 8) or o, t)
        same = a == b
        n += 1
        bad += not same
        print('%-10s %08X flags %08X broken by the %s: host %s | guest %s %s' % (TYPES[t], prop, h.u32(o + 12), 'guest' if by else 'host', a, b,
              '' if same else '<-- DIFFERENT'), flush=True)
    print('END %d broken, %d different; alive %s' % (n, bad, [x.alive() for x in (h, c)]))


main()
