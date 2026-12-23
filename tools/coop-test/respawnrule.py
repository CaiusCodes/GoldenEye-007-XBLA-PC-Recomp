# Respawns and the mission's end (2 copies, god mode off, coopn.sh ... --ge_coop_respawns=1 or -1).
# respawnrule.py T M R tag <respawns: 1 or -1>
# 1: the guest dies and comes back, dies again (out), the host's FIRST death must not end the mission; the host comes
#    back, dies again, and now the mission fails. -1: both down for 10 s doesn't end it, both come back.
import sys, time
sys.path.insert(0, sys.argv[1])
from objlib import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g
limit = int(sys.argv[5])
G = [h, g]
t0 = time.time()


def dead(x, i): return x.u32(player(x, i) + 480) != 0
def state(): return 'dead on host %d %d, on guest %d %d, over %s %s' % (dead(h, 0), dead(h, 1), dead(g, 0), dead(g, 1), h.u32(0x830878DC), g.u32(0x830878DC))
def say(what): print('%6.1f %s: %s' % (time.time() - t0, what, state()), flush=True)


def kill(i):
    for k in range(6):
        G[i].send('HARM=2'); time.sleep(1.0)
        if dead(G[i], i): return True
    return False


def back(i, secs=20):
    t = time.time()
    while time.time() - t < secs:
        G[i].send('START'); time.sleep(0.7)
        if not dead(G[i], i): time.sleep(1.5); return not dead(h, i) and not dead(g, i)
    return False


def over(secs):
    t = time.time()
    while time.time() - t < secs:
        if h.u32(0x830878DC) >= 8: return True
        time.sleep(0.25)
    return False


bad = []
def check(what, ok):
    say(('ok   ' if ok else 'FAIL ') + what)
    if not ok: bad.append(what)


say('start')
if limit >= 0:
    for n in range(limit):
        check('guest dies', kill(1)); time.sleep(4)
        check('guest comes back (%d)' % (n + 1), back(1))
    check('guest dies, none left', kill(1)); time.sleep(5)
    check('guest cannot come back', not back(1, 5))
    P.shot('guest_out')
    for n in range(limit):
        check('host dies', kill(0))
        check('mission goes on 10 s with every Bond down', not over(10))
        P.shot('both_down_%d' % n)
        check('host comes back (%d)' % (n + 1), back(0))
        time.sleep(6)
        P.shot('host_back_%d' % n)
    check('host dies, none left', kill(0))
    check('mission fails now', over(15))
    time.sleep(8); P.shot('end')
else:
    check('guest dies', kill(1)); check('host dies', kill(0))
    check('mission goes on 10 s with every Bond down', not over(10))
    P.shot('both_down')
    check('guest comes back', back(1)); check('host comes back', back(0))
    check('mission goes on', not over(4))
    P.shot('both_back')
print('PASS' if not bad else 'FAIL: ' + '; '.join(bad))
