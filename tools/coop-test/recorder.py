# Statue's flight recorder (tag 1): the level script puts it on one of nine pads at random once flag 0x00800000 is set.
# Same place on every PC? The flag is set here on the host by hand. recorder.py T M R tag  (NET_STAGE=22)
import sys, time
sys.path.insert(0, sys.argv[1])
from objlib import *
from poke import Poker
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
for x in (h, g): x.send('CVAR=ge_coop_test_list_tags=10')
time.sleep(1.5)
obj = P.tag_obj(1); prop = h.u32(obj + 16)
pos = lambda x: tuple(round(x.f32(prop + o)) for o in (12, 16, 20))
print('tag 1', '%08X' % prop, 'before: host', pos(h), 'guest', pos(g))
FL = 0x83062BC4
Poker(h).w32(FL, h.u32(FL) | 0x00800000)
for k in range(6):
    time.sleep(1); print('host', pos(h), 'guest', pos(g), 'flags %08X %08X' % (h.u32(FL), g.u32(FL)))
print('PASS' if pos(h) == pos(g) else 'FAIL', P.log_lines('COOPB', 'on pad', 2), P.log_lines('COOPA', 'on pad', 2))
