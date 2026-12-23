# exitdeath.py <T> <M> <R> <tag> <who dies 0/1/-> <exit pad> <list id hex>: does the level's exit script survive a Bond's death? Reads the list
# every level-script chr stands in on both PCs, kills one Bond (HARM=2, god off), respawns it, reads again, then sends the guest and the host to the exit.
import sys, struct
sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); h, g = P.h, P.g; who = sys.argv[5]; pad = int(sys.argv[6]); LID = int(sys.argv[7], 16)
wait_fp(P); settle(P)
def table(x):
    ai = x.u32(AITABLE); t = {}
    for k in range(400):
        p = x.u32(ai + 8 * k)
        if not p: break
        t[p] = x.u32(ai + 8 * k + 4)
    return t
def slots(x):   # chr records whose list is one of the level's own
    t = {p: i for p, i in table(x).items() if 0x1000 <= i < 0x1100}; out = {}
    top = x.u32(AITABLE) & ~0xFFF
    for blk in range(0x44680000, 0x44800000, 0x1000):
        try: d = x.read(blk, 0x1000)
        except Exception: continue
        if not d or len(d) < 0x1000 or blk == top: continue
        for o in range(0, 0x1000, 4):
            i = t.get(struct.unpack_from('>I', d, o)[0])
            if i is not None and not x.u32(blk + o - 0x104 + 24): out.setdefault(i, blk + o - 0x104)
    return out
S = {'host': (h, slots(h)), 'guest': (g, slots(g))}
def show(n):
    say(n, {w: {'%X' % i: '%X+%X' % ailist_of(x, c) for i, c in s.items()} for w, (x, s) in S.items()})
show('before')
for w1 in who.replace('-', ''):   # '1', '0' or '10': one Bond after the other
    i = int(w1); x = (h, g)[i]
    for y in (h, g): y.send('CVAR=ge_coop_test_god=false')
    time.sleep(0.5); x.send('HARM=2'); t0 = time.time(); left = {}
    while time.time() - t0 < 9:
        for w, (y, s) in S.items():
            if LID in s and w not in left and ailist_of(y, s[LID])[0] != LID: left[w] = round(time.time() - t0, 1); say('   exit script left its list on the', w, '%.1f s after the harm' % left[w], '%X+%X' % ailist_of(y, s[LID]), 'dead words', [health(y, k)[1] for k in (0, 1)])
        time.sleep(0.05)
    for k in range(4):
        x.send('START'); time.sleep(4)
        if health(x, i)[1] == 0: break
    say('respawned', health(x, i)); show('after the death')
    for y in (h, g): y.send('CVAR=ge_coop_test_god=true')
for w, y in (('guest', g), ('host', h)):
    warp(y, pad); step(y); t0 = time.time(); m = h.u32(MATCH)
    say(w, 'at the exit', [round(v) for v in bpos(y, 0 if w == 'host' else 1)])
    if ending(P, 25): say('the level ended by the', w); break
    say('NO END by the', w, '25 s in the exit room', flags(P))
P.shot('end'); say('crashed', crashed(P))
