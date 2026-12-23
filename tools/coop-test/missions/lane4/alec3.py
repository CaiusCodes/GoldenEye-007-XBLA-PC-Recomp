# alec3.py <T> <M> <R> <tag> [secs near] [host pad near] [host pad away]: the third stands before 006 while the host waits by the decoder door (room of pad 99), then the host goes away.
# Prints the script flags (0x100 = 006 done, 0x10 = "a Bond left"), the restart lines (text 0C16) in the host's log and the host's health word.
import sys
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); secs = float(sys.argv[5]) if len(sys.argv) > 5 else 30
near = int(sys.argv[6]) if len(sys.argv) > 6 else 100; away = int(sys.argv[7]) if len(sys.argv) > 7 else 84
h, c = P.h, P.c; A = (8698, -423, -3194); wait_fp(P); settle(P); f = logfile(P, 'COOPA')
texts = lambda: open(f, encoding='utf-8', errors='replace').read().count('prints text 0C16')
def watch(note, secs):
    t = time.time(); last = None; n0 = texts()
    while time.time() - t < secs:
        k = ('/'.join('%X' % x.u32(STAGE_FLAGS) for x in P.xs), [health(h, i)[1] for i in range(P.n)])
        if k != last: print('   %s %5.1f s flags %s dead words %s restart lines so far %d' % (note, time.time() - t, k[0], k[1], texts() - n0), flush=True); last = k
        if all(x.u32(STAGE_FLAGS) & 0x100 for x in P.xs): return time.time() - t
        time.sleep(0.2)
    print('   %s: %d restart lines in %.0f s' % (note, texts() - n0, secs), flush=True)
    return None
warp(h, near); warp(c, 125, face=(A[0], A[2])); together(P, 5); where(P, 'the host by the decoder door')
say('006 done with the host by the door:', watch('host near', secs)); P.shot('alec_near')
warp(h, away); say('host moved to pad', away); say('006 done with the host away, after', watch('host away', 45)); P.shot('alec_away'); P.report('006')
