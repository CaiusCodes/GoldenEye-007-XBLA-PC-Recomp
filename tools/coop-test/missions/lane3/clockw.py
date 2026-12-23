# clockw.py <tools> <M> [secs]: the countdown clock on both PCs, every change: hide bits (0 = shown), running, seconds
import sys,time; sys.path.insert(0, sys.argv[1])
from objlib import *; from natlib import *
P = Pair(sys.argv[2], sys.argv[2], 'clock'); last = None; t = time.time(); S = float(sys.argv[3]) if len(sys.argv) > 3 else 5
while time.time() - t < S:
    try:
        r = [(x.u32(0x82424BC8), x.u32(0x82F3437C), x.u32(player(x, i) + 480), x.u32(0x82F1F920)) for i, x in enumerate((P.h, P.g))]; c = [round(x.f32(0x82F34380) / 60, 1) for x in (P.h, P.g)]
    except TypeError: time.sleep(.5); continue
    if r != last: print('%s host hide %X run %d dead %d cam %d %s s | guest hide %X run %d dead %d cam %d %s s' % ((time.strftime('%T'),) + r[0] + (c[0],) + r[1] + (c[1],)), flush=True); last = r
    time.sleep(.1)
