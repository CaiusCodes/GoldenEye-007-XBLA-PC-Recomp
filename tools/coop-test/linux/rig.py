# The Linux side of rig.py (same names), for the native Linux build on a Steam Deck: the copies are this process's
# children, so their memory can be read through /proc/<pid>/mem without extra rights. Copy the folder's *.py files
# to the Deck, then put this file over rig.py there; start everything from one run: deckrun.py.
import os, struct, subprocess, time

HOST_BASE = 0x100000000
SMALL = os.environ.get('GE_TEST_BIG', '') != '1'
LANE = int(os.environ.get('GE_COOP_LANE') or 0)
SMALL_W, SMALL_H = 640, 360
RUNNING = {}  # folder -> Game


def key(folder):
    return os.path.realpath(folder)


class Game:
    def __init__(self, folder, pipe_name='pipe.txt', extra_args=None):
        self.folder, self.pipe = folder, os.path.join(folder, pipe_name)
        self.extra = extra_args or []
        self.proc = self.h = None

    def start(self):
        open(self.pipe, 'w').close()
        args = [os.path.join(self.folder, 'GoldenEye 007'), '--ge_debug_input_file=' + self.pipe,
                '--ge_show_setup=false', '--fullscreen=false', '--ge_unlock_all=true'] + self.extra
        if SMALL:
            args += ['--ge_window_width=%d' % SMALL_W, '--ge_window_height=%d' % SMALL_H]
        out = open(os.path.join(self.folder, 'game-out.log'), 'w')
        self.proc = subprocess.Popen(args, cwd=self.folder, stdout=out, stderr=subprocess.STDOUT)
        self.pid = self.proc.pid
        self.h = open('/proc/%d/mem' % self.pid, 'rb', buffering=0)
        RUNNING[key(self.folder)] = self
        return self

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def send(self, *words):
        with open(self.pipe, 'a') as f:
            for w in words:
                f.write(w + '\n')

    def read(self, addr, n):
        try:
            self.h.seek(HOST_BASE + addr)
            return self.h.read(n) or None
        except OSError:  # not mapped yet
            return None

    def _un(self, fmt, addr, n):
        b = self.read(addr, n)
        return struct.unpack(fmt, b)[0] if b and len(b) == n else None

    def u32(self, addr):
        return self._un('>I', addr, 4)

    def s32(self, addr):
        return self._un('>i', addr, 4)

    def f32(self, addr):
        return self._un('>f', addr, 4)

    def u8(self, addr):
        return self._un('>B', addr, 1)

    def wait_for(self, fn, timeout=60, step=0.1):
        t0 = time.time()
        while time.time() - t0 < timeout and self.alive():
            v = fn()
            if v:
                return v
            time.sleep(step)
        return None

    def menu(self):
        return self.s32(0x8272B35C)

    def stage(self):
        return self.s32(0x82423E00)

    def stop(self):
        if self.alive():
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()


def players(g):
    return [g.u32(0x82F1FA98 + 4 * i) for i in range(4)]


def attach(folder, pid, pipe_name='pipe.txt'):
    return RUNNING[key(folder)]


def find_pid(folder):
    g = RUNNING.get(key(folder))
    return g.pid if g else None
