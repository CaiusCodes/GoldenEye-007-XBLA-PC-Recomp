# Regression: the solo campaign in a co-op build with co-op left off. Starts one copy (COOPA by default) with
# no co-op settings, picks a mission from the menus (MENUXY menu units), Agent, and checks: the stage loads,
# guards there, the Bond walks, no co-op code ran (no GECOOP stage line in the log).
# Usage: solo.py <tag> [mission column 1-5 on the first row, default 1 = Dam]   env FOLDER
import sys, os, time, glob, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import Game, players

M = os.environ.get('GE_COOP_TEST_DIR', os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'mp-test'))).replace('\\', '/') + '/'
tag = sys.argv[1]
col = int(sys.argv[2]) if len(sys.argv) > 2 else 1
folder = os.environ.get('FOLDER', M + 'COOPA')
g = Game(folder, extra_args=['--ge_mouselook_enable=false']).start()


def click(xy, wait=2.0):
    g.send('MENUXY=' + xy)
    time.sleep(0.4)
    g.send('MENUXY=' + xy)
    time.sleep(0.05)
    g.send('A')
    time.sleep(wait)


t0 = time.time()
while time.time() - t0 < 120 and g.menu() != 7:
    if int(time.time() - t0) % 3 == 0:
        g.send('START')
    time.sleep(1)
print('main menu', g.menu() == 7)
g.send('A')  # Select Mission (the main menu's first row)
time.sleep(3)
print('menu after Select Mission', g.menu())
click('%d,62' % (73 + 70 * (col - 1)), 3)
print('menu after mission', g.menu())
click('106,186', 3)  # Agent
print('menu after difficulty', g.menu())
for i in range(40):
    if g.stage() not in (90, None, -1) and g.stage() < 60:
        break
    time.sleep(1)
time.sleep(8)
# The stage number changes before the load ends, and the solo Bond's prop only exists once the intro is
# over: wait for it, pressing START (skips the intro) every 5 s.
pr = 0
for i in range(40):
    p = players(g)[0]
    pr = g.u32(p + 428) if p else 0
    if pr:
        break
    if i % 5 == 4:
        g.send('START')
    time.sleep(1)
time.sleep(3)
# Walk forward; while the Bond does not move the intro is still on (START skips it) or START opened the
# watch (START closes it): press START and try again.
a = b = None
for attempt in range(6):
    a = (g.f32(pr + 12), g.f32(pr + 20)) if pr else None
    for _ in range(10):
        g.send('SUP')
        time.sleep(0.03)
    time.sleep(2.5)
    b = (g.f32(pr + 12), g.f32(pr + 20)) if pr else None
    if a and b and math.dist(a, b) > 5:
        break
    g.send('START')
    time.sleep(4)
st = g.stage()
nguards = 0
prop = g.u32(0x82F3038C)
n = 0
while prop and n < 3000:
    nguards += g.u8(prop) == 3
    prop = g.u32(prop + 40)
    n += 1
log = sorted(glob.glob(os.path.join(folder, 'logs', '*.log')), key=os.path.getmtime)[-1]
text = open(log, encoding='utf-8', errors='replace').read()
g.send('CAPTURE=%s_solo' % tag)
time.sleep(1)
print('stage %s, players %d, guards %d, walked %s, co-op lines %d, crashed %s, alive %s' % (
    st, sum(1 for q in players(g) if q), nguards, round(math.dist(a, b)) if a and b else None,
    text.count('GECOOP stage'), 'Game crashed' in text, g.alive()))
if '--keep' not in sys.argv:
    g.stop()
