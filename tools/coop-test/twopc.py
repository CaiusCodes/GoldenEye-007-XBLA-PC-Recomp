# A co-op match between this PC and another machine (the Steam Deck), each with its own network address.
# Usage (after source lane.sh <n>): twopc.py <deck: host|guest> <tag> <script|-> [game args for both...]
#   env NET_STAGE as netn.py; DECK_SSH = ssh's options and user@address; DECK_RUN, DECK_ASSETS = the unpacked release's
#   runtime folder and the package's assets there; PC_ADDRESS = this PC's LAN Address setting (none: the game picks one).
# The PC's copy is always this lane's COOPB folder, whether it hosts or joins: Windows Firewall asks once per folder.
# The start (netn.py) and the script (objdam.py ...) run here unchanged: the Deck's copy is driven over SSH by
# linux/deckserve.py (with linux/decktwo.sh and linux/rig.py in ~/ge-test/coop there).
import json, os, runpy, shlex, subprocess, sys, threading, time, traceback
D = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, D)
import rig, objlib

deck_role, tag, script = sys.argv[1:4]
extra = sys.argv[4:]
M = os.environ['GE_COOP_TEST_DIR'].replace('\\', '/').rstrip('/')
DECK = M + ('/COOPA' if deck_role == 'host' else '/COOPB')  # its name in the scripts
RUNNING = {}
PAGE = 1024
LocalGame = rig.Game


def key(folder):
    return os.path.normcase(os.path.abspath(folder))


def own_address(args):
    # netn.py's loopback addresses are for copies on one PC; here each machine finds its own, as for a player.
    return [a for a in args if not a.startswith('--net_address=')]


class LocalCopy(LocalGame):
    def __init__(self, folder, pipe_name='pipe.txt', extra_args=None):
        mine = ['--net_address=' + os.environ['PC_ADDRESS']] if os.environ.get('PC_ADDRESS') else []
        super().__init__(M + '/COOPB', pipe_name, own_address(extra_args or []) + mine)
        self.name = folder

    def start(self):
        super().start()
        self.pid = self.proc.pid
        RUNNING[key(self.name)] = self
        return self


class DeckCopy(LocalGame):
    """The copy on the Deck, with Game's functions."""

    def __init__(self, folder, pipe_name='pipe.txt', extra_args=None):
        self.folder, self.extra = folder, own_address(extra_args or [])
        self.lock, self.pages, self.proc, self.pid = threading.Lock(), {}, None, 0

    def start(self):
        words = ['bash', '~/ge-test/coop/decktwo.sh'] + [shlex.quote(w) for w in
                                                         [os.environ['DECK_RUN'], os.environ['DECK_ASSETS']] + self.extra]
        self.proc = subprocess.Popen(['ssh'] + shlex.split(os.environ['DECK_SSH']) + [' '.join(words)],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='utf-8')
        first = self.proc.stdout.readline().strip()
        if first != 'up':
            raise RuntimeError('the Deck says: ' + first)
        RUNNING[key(self.folder)] = self
        return self

    def ask(self, line):
        with self.lock:
            try:
                self.proc.stdin.write(line + '\n')
                self.proc.stdin.flush()
                return self.proc.stdout.readline().rstrip('\n')
            except OSError:
                return ''

    def alive(self):
        return self.proc is not None and self.proc.poll() is None and self.ask('a') == '1'

    def send(self, *words):
        for w in words:
            self.ask('s ' + w)

    def read(self, addr, n):
        # Whole pages, kept for 15 ms: a script walks a list of records with thousands of small reads.
        first = addr // PAGE * PAGE
        if addr + n > first + PAGE:
            b = self.ask('r %x %d' % (addr, n))
            return bytes.fromhex(b) if b not in ('', '-') else None
        came, b = self.pages.get(first, (0, None))
        if time.time() - came > 0.015:
            text = self.ask('r %x %d' % (first, PAGE))
            b = bytes.fromhex(text) if text not in ('', '-') else None
            self.pages[first] = (time.time(), b)
        return b[addr - first:addr - first + n] if b else None

    def lines(self, text, n):
        return json.loads(self.ask('l %d %s' % (n, text)) or '[]')

    def stop(self):
        try:
            self.proc.stdin.write('q\n')
            self.proc.stdin.flush()
            self.proc.wait(30)
        except (OSError, subprocess.TimeoutExpired):
            self.proc.kill()


def Copy(folder, pipe_name='pipe.txt', extra_args=None):
    return (DeckCopy if key(folder) == key(DECK) else LocalCopy)(folder, pipe_name, extra_args)


def log_lines(self, folder, pattern, n=3):
    g = RUNNING[key(self.M + folder)]
    if isinstance(g, DeckCopy):
        return [l.split('GECOOP', 1)[-1].strip() for l in g.lines(pattern, n)]
    return local_log_lines(self, 'COOPB', pattern, n)


rig.Game = Copy
rig.attach = lambda folder, pid, pipe_name='pipe.txt': RUNNING[key(folder)]
rig.find_pid = lambda folder: RUNNING[key(folder)].pid
local_log_lines, objlib.Pair.log_lines = objlib.Pair.log_lines, log_lines

try:
    sys.argv = [D + '/netn.py', '2', tag] + extra
    runpy.run_path(sys.argv[0], run_name='__main__')
    if script != '-':
        words = script.split()
        sys.argv = [os.path.join(D, words[0]), M] + words[1:]
        runpy.run_path(sys.argv[0], run_name='__main__')
except BaseException:
    traceback.print_exc()
for g in list(RUNNING.values()):
    deck = isinstance(g, DeckCopy)
    who = 'the Deck' if deck else 'this PC'
    print('%s alive at the end: %s' % (who, g.alive()))
    if deck:
        log = g.lines('', 200000)
        with open(M + '/results/%s.deck.log' % tag, 'w', encoding='utf-8') as f:
            f.write('\n'.join(log) + '\n')
    g.stop()
