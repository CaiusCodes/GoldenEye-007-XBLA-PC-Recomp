# Guards made during play killed by a guest at once (the guest crash found by the network run): the host
# clones a guard beside its Bond, the guest shoots its nearest guard straight away, again and again.
# Usage: clonekill.py <cycles> <host folder> <guest folder>
import sys, os, time, glob
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid

cycles = int(sys.argv[1])
hf, gf = sys.argv[2], sys.argv[3]
h, g = attach(hf, find_pid(hf)), attach(gf, find_pid(gf))
h.send('CVAR=ge_coop_test_spawn_at_bond=true')
for k in range(cycles):
    h.send('CVAR=ge_coop_test_spawn=1')
    time.sleep(0.4)
    g.send('CVAR=ge_coop_test_hit=3')
    time.sleep(4)
    if not (h.alive() and g.alive()):
        print('cycle', k, 'a copy EXITED: host', h.alive(), 'guest', g.alive())
        break
for name, f in (('host', hf), ('guest', gf)):
    log = sorted(glob.glob(os.path.join(f, 'logs', '*.log')), key=os.path.getmtime)[-1]
    t = open(log, encoding='utf-8', errors='replace').read()
    print(name, 'crashed', 'Game crashed' in t, 'clones', t.count('GECOOP test: copy of guard'), 'copies shown',
          t.count('shown here as'), 'removed here', t.count('removing'), 'drops skipped (never shown)',
          t.count('skipped: never shown'), 'drops done', t.count('guard event 3 '))
print('alive', h.alive(), g.alive())
