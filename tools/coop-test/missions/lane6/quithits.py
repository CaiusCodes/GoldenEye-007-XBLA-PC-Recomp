# After a player has quit: the remaining guests (B, C) hit guards; does the host apply it and does the guard die everywhere?
import sys, time, os
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from w6lib import *
from rig import attach, find_pid
M = sys.argv[2].rstrip('/') + '/'
G = {c: attach(M + c, find_pid(M + c)) for c in ('COOPA', 'COOPB', 'COOPC')}
import glob
def log(c, pat):
    f = sorted(glob.glob(M + c + '/logs/*.log'), key=os.path.getmtime)[-1]
    return [l for l in open(f, encoding='utf-8', errors='replace') if pat in l]
h = G['COOPA']
live = lambda x: len([1 for p, c, pos, act in chrs(x) if act not in (4, 5)])
for c, i in (('COOPB', 1), ('COOPC', 2)):
    for n in range(4):
        s0, a0, k0 = len(log(c, 'sent to the host')), len(log('COOPA', 'hit')), live(h)
        G[c].send('CVAR=ge_coop_test_hit=3'); time.sleep(3)
        print(c, 'sent', len(log(c, 'sent to the host')) - s0, 'host log lines with hit', len(log('COOPA', 'hit')) - a0,
              'living guards on A B C:', [live(x) for x in G.values()], 'before', k0, flush=True)
time.sleep(10)
print(log('COOPA', 'GECOOP net:')[-1][12:170])
