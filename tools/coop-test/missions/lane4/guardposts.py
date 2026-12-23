# guardposts.py: Control's defence of Natalya. Attackers 28 / 29 appear at pads 63 / 69 on the upper level 1 s after the last one is gone, run
# round the back catwalk and reach the floor about 16 s later at the foot of the east / west stairs; from the floor they shoot only at Natalya.
# The host waits at the east stairs (pad 115), the guest at the west ones (pad 109), both well within the 1500 Natalya needs a Bond in.
import sys, threading
if len(sys.argv) > 3: sys.path.insert(0, sys.argv[1]); sys.path.insert(0, sys.argv[3])
from l4 import *
POST = {0: (28, 115, (703, 100, 10)), 1: (29, 109, (-703, 100, 10))}


def post(P, who, stop, kills, log=False):
    x = (P.h, P.g)[who]; n, pad, foot = POST[who]
    aimed = False; seen = None
    q = pad_pos(x, pad) if 'pad_pos' in globals() else None
    warp(x, pad, face=(foot[0], foot[2])); home = bpos(x, who)
    while not stop[0]:
        c = chr_by_num(x, n)
        low = c and c[2][1] < 330 and not is_dead(P.h, n)   # on the stairs or the floor
        if low and seen is None: seen = time.time()
        if not low and seen is not None:
            kills[who].append(round(time.time() - seen, 1)); seen = None
            if log: say('   attacker', n, 'killed by', 'guest' if who else 'host', '%.1f s after it came down' % kills[who][-1])
        if low:
            aimed = False
            if d2(c[2], bpos(x, who)) > 900 or not shoot_chr(P, who, c, shots=2, need_view=True):
                if time.time() - seen > 1.5: hunt(P, who, [n], secs=4, quiet=True)
            continue
        if d2(bpos(x, who), home) > 60: warp(x, pad, face=(foot[0], foot[2])); aimed = False
        others = [c for c in chrs(x) if hostile(x, c, (79, 6, 8)) and d2(c[2], home) < 700 and c[2][1] < 250]
        if others:
            shoot_chr(P, who, min(others, key=lambda c: d2(c[2], home)), shots=2, need_view=True); aimed = False
        elif not aimed:
            snap(x, who, foot[0], foot[1] + 30, foot[2]); aimed = True
        time.sleep(0.05)


if __name__ == '__main__':
    P = Pair(sys.argv[2], sys.argv[3], sys.argv[4]); stop = [False]; kills = [[], []]
    settle(P); top_up(P)
    ths = [threading.Thread(target=post, args=(P, w, stop, kills, True), daemon=True) for w in (0, 1)]
    [t.start() for t in ths]
    T = time.time()
    while time.time() - T < float(sys.argv[5]): top_up(P); time.sleep(0.5)
    P.shot('posts'); stop[0] = True; time.sleep(2); say('kill times host', kills[0], 'guest', kills[1])
