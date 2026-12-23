# civ.py <tools> <M> <R> <tag> [only=guest|host]: Streets' civilians: the Bonds shoot them in turn until the rule fails. Real shots; the shooter is warped near.
import sys; sys.path.insert(0, sys.argv[3])
from l3lib import *
T = L3(); h, g, P = T.h, T.g, T.P; T.wait_play(); T.gun(0); T.gun(1)
only = [1 if a.endswith('guest') else 0 for a in sys.argv if a.startswith('only=')]
kills, miss, seen, k = [0, 0], 0, 0, 0
def civs(x): return [(x.u32(c[1]) >> 16, c) for c in chrs(x) if x.u32(c[1]) >> 16 in (39, 40, 41) and c[3] not in (4, 5)]
def left(want=0x82D54848):
    """The civilians script's own counter (list 100A, chr+0x10D, 15 at the start) on each PC."""
    out = []
    for x in T.x:
        b = x.read(0x44600000, 0x180000) or b''; k = b.find(want.to_bytes(4, 'big')); v = []
        while k >= 0: v.append(b[k + 9]); k = b.find(want.to_bytes(4, 'big'), k + 1)
        out.append(v)
    return out
def stats(): return [[x.u32(0x82F1FAB0 + 112 * i + 108) for i in (0, 1)] for x in T.x]
if 'valentin' in sys.argv:  # first Valentin, for the longer clock
    vp = T.chr(31)[2]; warp(g, pads_near(h, vp[0], vp[2], 150, 600)[0][1], face=(vp[0], vp[2]))
    T.say('Valentin done', T.wait(lambda: T.flags()[0] & 0x20000, 60)); LIMIT = 365
else: LIMIT = 165
t = time.time()
while time.time() - t < LIMIT and not T.over():
    f = T.flags()
    if f[0] is None or f[1] is None: break
    new = (f[0] | f[1]) & 0x1C00
    if new != seen:
        time.sleep(1.0); f = T.flags(); T.say('script counter host/guest', left()); T.say('kills host/guest', kills, 'FLAGS', T.flagtext()); T.shot('civ%X' % ((new ^ seen) >> 8)); P.report('civ %X' % new); seen = new
        if new & 0x1000: break
    c = civs(h)
    if not c: time.sleep(.2); continue
    w = only[0] if only else sum(kills) % 2; x = T.x[w]; n, r = c[0]
    if d2(bpos(x, w), r[2]) > 900 or miss > 1:
        pads = pads_near(h, r[2][0], r[2][2], 150, 700)
        if not pads: time.sleep(.3); continue
        warp(x, pads[miss % len(pads)][1], face=(r[2][0], r[2][2])); time.sleep(.4)
    if T.snipe(w, n, shots=4, gap=.25) is not None: kills[w] += 1; miss = 0; T.say('Bond', w, 'shot civilian', n, 'kills', kills, 'civilians alive host/guest', len(civs(h)), len(civs(g)), T.flagtext(), 'script counter host/guest', left())
    else: miss += 1
import subprocess; print('ROOMLIST', subprocess.run([sys.executable, '-I', sys.argv[1] + '/roomlist.py', sys.argv[2]], capture_output=True, text=True, timeout=60).stdout.strip()[-400:], flush=True)
T.say('kills', kills, T.flagtext(), 'civilians killed per Bond, host copy / guest copy', stats()); P.report('end'); print('crashes:', T.crashed())
