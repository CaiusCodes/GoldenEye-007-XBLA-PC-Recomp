# lagpos.py <T> <M> <R> <tag>: where each PC has the host's Bond while he is warped and walks
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P
import threading
stop = []
def watch(who):
    t0 = time.time(); last = 0
    while not stop:
        a, b = bpos(h, who), bpos(g, who)
        if time.time() - last > .7: last = time.time(); print('   %5.1f Bond %d on host %s on guest %s apart %.0f' % (time.time() - t0, who, [round(v) for v in a], [round(v) for v in b], d2(a, b)), flush=True)
        time.sleep(.1)
for who, x in ((0, h), (1, g)):
    stop.clear(); w = threading.Thread(target=watch, args=(who,)); w.start()
    time.sleep(1.5); print('warp'); warp(x, 169, face=(9700, 24120)); time.sleep(1.5); print('walk'); T.go(who, [(9750, 24130), (10900, 24170)], near=90, secs=8); time.sleep(1.5); stop.append(1); w.join()
