# civ.py <T> <M> <R> <tag> [plan]: Caverns, more than 2 scientists killed = objective e failed. Prints each Bond's own civilian count on both PCs.
# plan: who kills the five scientists in turn, e.g. 11001 (1 guest, 0 host); no plan = only read the counts. Own fresh match each time.
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; plan = sys.argv[5] if len(sys.argv) > 5 else ''
SCI = tuple(int(v) for v in sys.argv[6].split(',')) if len(sys.argv) > 6 else (0x49, 0x4a, 0x4b, 0x54, 0x55)   # Facility: 51,52,53,54,55,58,59,60
def count(x): return [x.u32(0x82F1FAB0 + 112 * i + 0x6C) for i in (0, 1)]
def show(n): say(n, 'civilian counts [host Bond, guest Bond]: host PC', count(h), 'guest PC', count(g), 'dead', [hex(s) for s in SCI if is_dead(h, s)], '/', [hex(s) for s in SCI if is_dead(g, s)], flags(P))
if plan: wait_fp(P); settle(P)
if plan: together(P)
show('start')
for s, w in zip(SCI, plan):
    if is_dead(h, s): say('scientist', hex(s), 'already dead'); continue
    n0 = count(h), count(g); hunt(P, int(w), [s], secs=45, quiet=True); time.sleep(1.5)
    show('scientist %x by the %s:' % (s, 'guest' if w == '1' else 'host')); P.report('after scientist %x' % s)
if plan: time.sleep(3); P.report('end'); P.shot('civ'); say('crashed', crashed(P))
