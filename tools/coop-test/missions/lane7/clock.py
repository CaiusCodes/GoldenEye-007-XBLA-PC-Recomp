# clock.py <T> <M> <R> <tag>: Streets' countdown (started by hand) while one Bond is hit and down: hide bits and pictures on both PCs
import sys, struct; sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
from poke import Poker
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; wait_fp(P); settle(P)
bits = lambda: 'hide clock h %X g %X, lines h %X g %X, dead h %d g %d' % (h.u32(0x82424BC8), g.u32(0x82424BC8), h.u32(0x82F1F968), g.u32(0x82F1F968), h.u32(player(h, 0) + 480), g.u32(player(g, 1) + 480))
for x in (h, g):
    Poker(x).w32(0x82F34380, struct.unpack('>I', struct.pack('>f', 6 * 3600.0))[0]); Poker(x).w32(0x82F3437C, 1)
time.sleep(1); say(bits()); P.shot('before')
for who, y in ((0, h), (1, g)):
    y.send('CVAR=ge_coop_test_god=false'); time.sleep(.5)
    for k in range(9):
        if y.u32(player(y, who) + 480): break
        y.send('HARM=2')
        for _ in range(10): time.sleep(.1); s = bits(); (h.u32(0x82424BC8) or g.u32(0x82424BC8)) and _ in (0, 4) and say('  hit', k, s)
    time.sleep(3); say('down:', bits()); P.shot('down%d' % who)
    y.send('START'); time.sleep(3); y.send('CVAR=ge_coop_test_god=true'); say('back:', bits())
