# Co-op rules on two running copies (host, guest) in one co-op mission: what deaths do.
# Usage: rules.py <host folder> <guest folder> <tag> <scenario>
#   guest   - the guest dies; watch 15 s (no START), then START; where/how it comes back
#   host    - the same for the host
#   both    - both die together
#   complete_dead - the guest dies, then the host ends the mission as completed
import sys, os, time, glob
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, players, find_pid

hf, gf, tag, scen = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
h = attach(hf, find_pid(hf))
g = attach(gf, find_pid(gf))
out = open(os.path.join(os.environ.get('GE_COOP_RESULTS', os.path.dirname(os.path.abspath(__file__))), 'rules_%s.txt' % tag), 'a')


def say(*a):
    s = ' '.join(str(x) for x in a)
    print(s, flush=True)
    out.write(s + '\n')
    out.flush()


def st(m):
    res = []
    for p in players(m):
        if p:
            pr = m.u32(p + 428)
            pos = [round(m.f32(pr + o)) for o in (12, 20)] if pr else None
            res.append('h%.2f d%d @%s' % (m.f32(p + 484), m.s32(p + 480), pos))
    return res


def show(label):
    say(label, '| host sees', st(h), '| guest sees', st(g), '| stages', h.stage(), g.stage(), '| menus',
        h.menu(), g.menu(), '| alive', h.alive(), g.alive())


def saves(folder):
    res = {}
    for f in glob.glob(os.path.join(folder, 'userdata', '**', '*'), recursive=True):
        if os.path.isfile(f):
            res[os.path.relpath(f, folder)] = (os.path.getsize(f), os.path.getmtime(f))
    return res


def kill(victim):
    (g if victim == 1 else h).send('CVAR=ge_coop_test_god=false')
    time.sleep(0.5)
    h.send('CVAR=ge_coop_test_bond_hit_pct=400')
    time.sleep(0.2)
    h.send('CVAR=ge_coop_test_bond_hit=%d' % victim)


def god(victim):
    (g if victim == 1 else h).send('CVAR=ge_coop_test_god=true')


s0 = {hf: saves(hf), gf: saves(gf)}
show('%s: before' % scen)
if scen in ('guest', 'host'):
    victim = 1 if scen == 'guest' else 0
    vm = g if victim == 1 else h
    kill(victim)
    for i in range(8):
        time.sleep(2)
        show('t+%d' % (2 * i + 2))
        if i == 2:
            h.send('CAPTURE=%s_h_dead' % tag)
            g.send('CAPTURE=%s_g_dead' % tag)
    vm.send('START')
    say('  START pressed on the victim')
    for i in range(4):
        time.sleep(2)
        show('after START t+%d' % (2 * i + 2))
    god(victim)
    h.send('CAPTURE=%s_h_back' % tag)
    g.send('CAPTURE=%s_g_back' % tag)
elif scen == 'both':
    kill(1)
    time.sleep(0.3)
    kill(0)
    for i in range(6):
        time.sleep(2)
        show('t+%d' % (2 * i + 2))
        if i == 3:
            h.send('CAPTURE=%s_h_end' % tag)
            g.send('CAPTURE=%s_g_end' % tag)
elif scen == 'complete_dead':
    kill(1)
    time.sleep(3)
    show('guest down')
    h.send('CVAR=ge_coop_test_end_complete=true')
    time.sleep(0.3)
    h.send('CVAR=ge_coop_test_end_level=true')
    for i in range(4):
        time.sleep(2)
        show('t+%d' % (2 * i + 2))
        if i == 2:
            h.send('CAPTURE=%s_h_end' % tag)
            g.send('CAPTURE=%s_g_end' % tag)
    h.send('CVAR=ge_coop_test_end_complete=false')
    god(1)
time.sleep(1)
for f in (hf, gf):
    s1 = saves(f)
    changed = sorted(k for k in s1 if s0[f].get(k) != s1[k])
    say('  saves changed in', os.path.basename(f), changed)
