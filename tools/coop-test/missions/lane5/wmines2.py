# attach: the host fires his detonator again, up to 4 times; then throws two more and fires. wmines2.py T M R tag
import sys
src = open(sys.argv[3] + '/wmines.py', encoding='utf-8').read(); exec(src[:src.index('boot()\n')])
def fire(i, x, n):
    old = [{q for q, *_ in props(y, (7,))} for y in X]; seen = [set(), set()]
    print(N[i], 'item in hand', cur(x, i), 'right/left', x.u32(player(x, i) + 2344), 'ammo29', x.u32(player(x, i) + 4580 + 4 * 11)); x.send('FIRE=%d' % n); t0 = time.time()
    while time.time() - t0 < 3:
        for k, y in enumerate(X):
            for b in blasts(y, old[k]): seen[k].add(tuple(b))
        time.sleep(.01)
    print('   blasts host', sorted(seen[0]), 'guest', sorted(seen[1]), 'mines host', mines(h), 'guest', mines(g), flush=True)
for k in range(2): fire(0, h, 1)
for i, x in ((0, h), (1, g), (0, h)):
    print('---', N[i], 'mines in hand', give(x, i, 29))
    for turn in (0, 50): look(x, i, yaw(x, i) + turn, -35); time.sleep(.4); x.send('FIRE=1'); time.sleep(2.5)
    print('   thrown: host', mines(h), 'guest', mines(g)); print('   detonator', give(x, i, 30)); time.sleep(1); fire(i, x, 1)
