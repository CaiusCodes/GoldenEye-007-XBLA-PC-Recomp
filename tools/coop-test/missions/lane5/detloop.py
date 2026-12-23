# The detonator again and again: a Bond throws a remote mine, takes the detonator, pulls the trigger. detloop.py T M R tag [rounds]
#  every line: did the pull blow the mine on both PCs, how long until it was gone there; a second pull if the first did nothing.
import sys
src = open(sys.argv[3] + '/wmines.py', encoding='utf-8').read(); exec(src[:src.index('boot()\n')])
rounds = int(sys.argv[5]) if len(sys.argv) > 5 else 6
boot(); a0 = pad_pos(h, 92); far = pads_near(h, a0[0], a0[2], 3000, 6000); warp(g, 92); warp(h, far[0][1]); time.sleep(6)
placed = lambda x, i: [m for m in mines(x) if m[0] == i and m[1] != 4294967295]
def gone(i, secs):
    t0 = time.time(); at = [None, None]
    while time.time() - t0 < secs and None in at:
        for k, y in enumerate(X):
            if at[k] is None and not placed(y, i): at[k] = round(time.time() - t0, 2)
        time.sleep(.02)
    return at
for n in range(rounds):
    for i, x in ((0, h), (1, g)):
        a = give(x, i, 29); look(x, i, yaw(x, i) + 40, -40); time.sleep(.4)
        pulls = 0
        while pulls < 3 and not placed(x, i): x.send('FIRE=1'); pulls += 1; time.sleep(2.5)
        b = give(x, i, 30); time.sleep(1); had = (len(placed(h, i)), len(placed(g, i))); x.send('FIRE=1'); first = gone(i, 6); second = None
        if first[i] is None: x.send('FIRE=1'); second = gone(i, 6)
        print(n, N[i], 'in hand', a, b, 'throw pulls', pulls, 'mines', had, 'gone on (host, guest) after', first, '| second pull', second, flush=True); time.sleep(1.5)
print('alive', h.alive(), g.alive())
