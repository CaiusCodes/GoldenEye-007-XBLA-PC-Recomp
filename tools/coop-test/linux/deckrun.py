# One run on the Deck: start a co-op match with netn.py, then play a mission script in the same process (its
# children's memory can only be read by their parent). Usage: deckrun.py <mp-test dir> <n> <tag> <script|-> [extra
# game args...]   env NET_STAGE as netn.py. Stops the copies at the end.
import os, runpy, sys, time, traceback
D = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, D)
M, n, tag, script = sys.argv[1:5]
extra = sys.argv[5:]
os.environ['GE_COOP_TEST_DIR'] = M
import rig
try:
    sys.argv = [D + '/netn.py', n, tag] + extra
    runpy.run_path(sys.argv[0], run_name='__main__')
    if script != '-':
        sys.argv = [D + '/' + script, M]
        runpy.run_path(sys.argv[0], run_name='__main__')
except BaseException:
    traceback.print_exc()
for g in rig.RUNNING.values():
    print(os.path.basename(g.folder), 'alive at the end:', g.alive(), g.proc.returncode)
    g.stop()
