# N-copy online co-op start: host COOPA (127.0.0.5) and guests COOPB.. (127.0.0.6..) in one System Link match.
# Usage: netn.py <n copies> <tag> [extra args for all]   env NET_STAGE (default 33; 0 = use the lobby), NET_LOBBY clicks,
#   NET_GUEST_CLICKS (first guest's lobby), NET_HOLD=<file> (wait for it before the guests ready up)
import sys, time, os, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import Game, players, LANE

M = os.environ.get('GE_COOP_TEST_DIR', os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'mp-test'))).replace('\\', '/') + '/'
n, tag = int(sys.argv[1]), sys.argv[2]
extra = [a for a in sys.argv[3:] if a != '--keep']
stage = os.environ.get('NET_STAGE', '33')
stage_arg = ['--ge_coop_net_stage=' + stage] if stage != '0' else []
# A flag given twice stops the game reading any of them (no co-op stage, mouse look left on): an extra
# --ge_coop_real_sites replaces the default one.
sites = [] if any(a.startswith('--ge_coop_real_sites=') for a in extra) else ['--ge_coop_real_sites=820BF514']
common = ['--ge_debug_pads=1', '--ge_mouselook_enable=false'] + sites + stage_arg + extra
copies = []
for i in range(n):
    folder = M + 'COOP' + 'ABCD'[i]
    copies.append(Game(folder, extra_args=common + ['--net_address=127.0.%d.%d' % (LANE, 5 + i)]).start())
    time.sleep(2)
h = copies[0]
log = open(os.path.join(h.folder, tag + '-net.txt'), 'w')


def say(*a):
    s = ' '.join(str(x) for x in a)
    print(s, flush=True)
    log.write(s + '\n')
    log.flush()


def to_main(g):
    t0 = time.time()
    while time.time() - t0 < 120 and g.alive():
        if g.menu() == 7:
            return True
        if int(time.time() - t0) % 3 == 0:
            g.send('START')
        time.sleep(1)
    return False


def click(g, xy, wait=3.0):
    g.send('MENUXY=' + xy)
    time.sleep(0.5)
    g.send('MENUXY=' + xy)
    time.sleep(0.05)
    g.send('A')
    time.sleep(wait)


# The main menu's Multiplayer row: third with the cheats unlocked (Cheat Select Mission above it), second
# without (NET_MP_XY=261,158, for a copy run with --ge_unlock_all=false).
MP_XY = os.environ.get('NET_MP_XY', '261,185')
say('at main menu:', [to_main(g) for g in copies])
time.sleep(1.5)
click(h, MP_XY)   # Multiplayer
click(h, '82,141')    # System Link
click(h, '82,121', 4)  # Create match
say('host menu (lobby?)', h.menu())
for k, xy in enumerate(c for c in os.environ.get('NET_LOBBY', '').split(';') if c):
    click(h, xy, 1.5)
    h.send('CAPTURE=%s_h01_set%d' % (tag, k))
    time.sleep(0.5)
for i, gu in enumerate(copies[1:], 1):
    say('guest %d at main menu again:' % i, to_main(gu), gu.menu())
    time.sleep(2)
    click(gu, MP_XY)
    say('guest %d after Multiplayer: menu' % i, gu.menu())
    click(gu, '82,141')
    click(gu, '82,141', 6)  # Join match -> list
    click(gu, '71,121', 6)  # first match
    say('guest %d menu (lobby?)' % i, gu.menu())
    gu.send('CAPTURE=%s_g%d_lobby' % (tag, i))
    time.sleep(1)
    # NET_GUEST_CLICKS: menu-unit clicks on the first guest in the lobby (its player card), a capture after each.
    for k, xy in enumerate(c for c in os.environ.get('NET_GUEST_CLICKS', '').split(';') if c and i == 1):
        click(gu, xy, 1.5)
        gu.send('CAPTURE=%s_g1_click%d' % (tag, k))
        time.sleep(0.5)
    # NET_HOLD=<file>: wait (up to 15 min) for that file before the guests ready up, to drive the lobby by hand.
    hold = os.environ.get('NET_HOLD', '')
    t_hold = time.time()
    while hold and i == len(copies) - 1 and not os.path.exists(hold) and time.time() - t_hold < 900:
        time.sleep(1)
    gu.send('READY')
    time.sleep(3)
h.send('CAPTURE=%s_h02_lobby' % tag)
time.sleep(1)
for i in range(3):
    h.send('START')
    time.sleep(3)
    say('after START %d: menus' % (i + 1), [g.menu() for g in copies], 'stages', [g.stage() for g in copies])
t1 = time.time()
while time.time() - t1 < 60:
    if not all(g.alive() for g in copies):
        break
    if all(g.stage() not in (90, None) for g in copies):
        break
    time.sleep(0.5)
say('stages', [g.stage() for g in copies], 'alive', [g.alive() for g in copies])


def pos(g):
    out = []
    for p in players(g):
        if p:
            prop = g.u32(p + 428)
            out.append(tuple(round(g.f32(prop + o)) for o in (12, 16, 20)) if prop else None)
    return out


time.sleep(6)
for i, g in enumerate(copies):
    say('copy %d sees players %s' % (i, pos(g)))
    g.send('CAPTURE=%s_c%d_start' % (tag, i))
say('done; alive', [g.alive() for g in copies])
