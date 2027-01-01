# A Bond who comes back from death with START must not get stuck with a half-raised watch (audit 2026-12-31),
# and START must still raise and lower the watch afterwards.
# Start the copies with: NET_STAGE=33 bash coopn.sh 2 <tag> --ge_coop_test_difficulty=0 --ge_coop_skip_intro=true
# Usage: respawn_watch.py <mp-test dir>
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from objlib import *

P = Pair(sys.argv[1], None, 'respawn')
bad = 0
for who, x in ((1, P.g), (0, P.h)):
    word = lambda at: x.u32(x.u32(0x830CC800 + 4 * who) + at)
    dead, watch = (lambda: word(480)), (lambda: word(744))
    for round_ in range(3):
        x.send('CVAR=ge_coop_test_god=false'); time.sleep(0.5)
        for _ in range(8):
            x.send('HARM=2'); time.sleep(0.8)
            if dead(): break
        killed = bool(dead()); time.sleep(4)
        for _ in range(8):
            x.send('START'); time.sleep(0.3)
            if not dead(): break
            time.sleep(0.6)
        time.sleep(1.5); after = watch()
        x.send('START'); time.sleep(3); up = watch()
        x.send('START'); time.sleep(3); down = watch()
        ok = killed and not dead() and after == 0 and up == 5 and down == 0
        bad += not ok
        print('player', who, 'killed', killed, 'watch after coming back', after, 'START', up, 'START', down, 'ok' if ok else 'FAILED', flush=True)
sys.exit(1 if bad else 0)
