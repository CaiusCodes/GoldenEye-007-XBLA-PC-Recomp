# Co-op disconnects on running copies (host first, in a co-op mission). Kills one copy's process and watches
# the others: stage, menu, Bonds seen, guards still matching, alive.
# Usage: disc.py <tag> <scenario> <host folder> <guest folder>...
#   guest_play   - the last guest's process ends mid-mission
#   guest_trans  - the host ends the mission; while the end screen is up the last guest's process ends; the host
#                  goes back to the lobby and starts the next mission with whoever is left
#   host_play    - the host's process ends mid-mission; the guests should end it themselves after 20 s,
#                  go to the lobby (the game picks a new host) and play the next mission (NEXT) together
import sys, os, time, math, subprocess
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid, players

tag, scen = sys.argv[1], sys.argv[2]
folders = sys.argv[3:]
games = [attach(f, find_pid(f)) for f in folders]
pids = [find_pid(f) for f in folders]
out = open(os.path.join(os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__))), 'disc_%s.txt' % tag), 'a')


def say(*a):
    s = ' '.join(str(x) for x in a)
    print(s, flush=True)
    out.write(s + '\n')
    out.flush()


def guards(m):
    res = []
    prop = m.u32(0x82F3038C)
    n = 0
    while prop and n < 3000:
        if m.u8(prop) == 3:
            c = m.u32(prop + 8)
            if c:
                res.append((m.u8(c + 15), tuple(m.f32(prop + o) for o in (12, 16, 20))))
        prop = m.u32(prop + 40)
        n += 1
    return res


def unmatched(a, b):
    used = set()
    odd = 0
    for body, p in a:
        best, bd = None, 1e9
        for i, (b2, p2) in enumerate(b):
            if i in used or b2 != body:
                continue
            d = math.dist(p, p2)
            if d < bd:
                bd, best = d, i
        if best is None or bd > 60:
            odd += 1
        else:
            used.add(best)
    return odd


def kill(k):
    subprocess.run(['taskkill', '/F', '/PID', str(pids[k])], capture_output=True)
    say('  ended copy %d (pid %d)' % (k, pids[k]))


def show(label, live):
    rows = []
    for k in live:
        g = games[k]
        if not g.alive():
            rows.append('copy %d EXITED' % k)
            continue
        try:
            rows.append('copy %d stage %d menu %d players %d guards %d' % (
                k, g.stage(), g.menu(), sum(1 for p in players(g) if p), len(guards(g))))
        except Exception as e:
            rows.append('copy %d read failed %s' % (k, e))
    say(label, '|', '; '.join(rows))


live = list(range(len(games)))
if scen == 'guest_play':
    show('before', live)
    kill(len(games) - 1)
    live = live[:-1]
    for i in range(5):
        time.sleep(3)
        show('t+%d' % (3 * i + 3), live)
    for g in games[1:-1]:
        g.send('CVAR=ge_coop_test_hit=2')
    time.sleep(4)
    if len(live) > 1:
        say('  guards unmatched host vs guest 1:', unmatched(guards(games[0]), guards(games[1])))
elif scen == 'guest_trans':
    h = games[0]
    nxt = int(os.environ.get('NEXT', '34'))
    for g in games:
        g.send('CVAR=ge_coop_net_stage=%d' % nxt)
    h.send('CVAR=ge_coop_test_end_level=true')
    time.sleep(3)
    show('end screen', live)
    kill(len(games) - 1)
    live = live[:-1]
    time.sleep(2)
    for k in live:
        games[k].send('START')
    time.sleep(6)
    show('after START (lobby?)', live)
    for k in live[1:]:
        games[k].send('READY')
    time.sleep(3)
    for i in range(6):
        if all(games[k].stage() == nxt for k in live):
            break
        if h.menu() == 31:
            h.send('START')
        time.sleep(4)
    time.sleep(10)
    show('next mission?', live)
    if len(live) > 1:
        say('  guards unmatched host vs guest 1:', unmatched(guards(games[0]), guards(games[1])))
elif scen == 'host_play':
    show('before', live)
    kill(0)
    live = live[1:]
    for i in range(10):
        time.sleep(3)
        show('t+%d' % (3 * i + 3), live)
    for k in live:
        games[k].send('CAPTURE=%s_after_host_%d' % (tag, k))
    time.sleep(1)
    # The guests end the mission themselves after 20 s without the host: START leaves the end screen.
    for k in live:
        games[k].send('START')
    for i in range(4):
        time.sleep(3)
        show('after START t+%d' % (3 * i + 3), live)
    for k in live:
        games[k].send('CAPTURE=%s_menu_%d' % (tag, k))
    time.sleep(1)
    # The game made one of the guests the lobby's host: start the next co-op mission from there.
    nxt = int(os.environ.get('NEXT', '34'))
    for k in live:
        games[k].send('CVAR=ge_coop_net_stage=%d' % nxt)
    time.sleep(0.5)
    for k in live:
        games[k].send('READY')
    time.sleep(3)
    for i in range(8):
        if all(games[k].stage() == nxt for k in live):
            break
        for k in live:
            if games[k].menu() == 31:
                games[k].send('START')
        time.sleep(4)
    time.sleep(12)
    show('next mission from the new host?', live)
    if len(live) > 1:
        a1, b1 = guards(games[live[0]]), guards(games[live[1]])
        time.sleep(8)
        a2, b2 = guards(games[live[0]]), guards(games[live[1]])
        moved = [sum(1 for (x, p), (y, q) in zip(a1, a2) if math.dist(p, q) > 5),
                 sum(1 for (x, p), (y, q) in zip(b1, b2) if math.dist(p, q) > 5)]
        say('  guards unmatched between the two:', unmatched(a2, b2), '| guards that moved in 8 s:', moved)
say('done', [g.alive() for g in games])
