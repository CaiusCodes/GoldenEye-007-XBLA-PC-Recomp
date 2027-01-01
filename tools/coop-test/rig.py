# Co-op spike test rig: start a test copy, drive it through the debug input pipe,
# read guest memory, capture pictures. Test-only, never shipped.
import ctypes, ctypes.wintypes as wt, os, struct, subprocess, sys, threading, time

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
u32 = ctypes.WinDLL('user32', use_last_error=True)
PROCESS_VM_READ = 0x0010
PROCESS_QUERY_INFORMATION = 0x0400
HOST_BASE = 0x100000000  # where a copy usually maps the guest's memory (not always: see GuestBase)


class _MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_void_p), ('AllocationBase', ctypes.c_void_p),
                ('AllocationProtect', ctypes.c_ulong), ('PartitionId', ctypes.c_ushort),
                ('RegionSize', ctypes.c_size_t), ('State', ctypes.c_ulong), ('Protect', ctypes.c_ulong),
                ('Type', ctypes.c_ulong)]


k32.VirtualQueryEx.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(_MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
k32.OpenProcess.restype = ctypes.c_void_p
k32.ReadProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
k32.GetExitCodeProcess.argtypes = [ctypes.c_void_p, ctypes.POINTER(wt.DWORD)]


def GuestBase(h):
    # The SDK maps the guest's 4 GB at 0x100000000, or further up when that range is taken in the
    # process (seen: 0x200000000 in one copy of four). The mapping is a MEM_MAPPED view at a 4 GB
    # boundary.
    for k in range(1, 16):
        b = k << 32
        m = _MBI()
        if k32.VirtualQueryEx(h, ctypes.c_void_p(b), ctypes.byref(m), ctypes.sizeof(m)) and \
                m.State != 0x10000 and m.AllocationBase == b and m.Type == 0x40000:
            return b
    return None  # not mapped yet (the copy is still starting)


# Test windows are small and out of the way (j 2026-12-20: "in the background, maybe on the bottom right of
# my screen in a small window"): 640x360, in a row along the bottom right of the main screen, the first copy
# (COOPA) in the corner. GE_TEST_BIG=1 keeps the game's own 1280x720 where it puts it.
SMALL = os.environ.get('GE_TEST_BIG', '') != '1'
# GE_COOP_LANE=1..8 (lane.sh): several matches side by side, 480x270, one row per lane, four rows a column.
LANE = int(os.environ.get('GE_COOP_LANE') or 0)
SMALL_W, SMALL_H = (480, 270) if LANE else (640, 360)
HWND_BOTTOM = 1  # behind the windows someone is working in; a click still brings a copy forward
SWP_NOSIZE, SWP_NOZORDER, SWP_NOACTIVATE = 0x0001, 0x0004, 0x0010
u32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
u32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
u32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
_ENUM = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)


try:
    u32.SetProcessDPIAware()  # window and screen positions in real pixels (the game's window is DPI-aware)
except Exception:
    pass


def ProcessWindow(pid):
    # The copy's visible top-level window, or None.
    found = []

    def cb(hwnd, _):
        owner = wt.DWORD()
        u32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and u32.IsWindowVisible(hwnd) and u32.GetWindowTextLengthW(hwnd) > 0:
            found.append(hwnd)
            return False
        return True

    u32.EnumWindows(_ENUM(cb), 0)
    return found[0] if found else None


def PlaceSmall(pid, slot):
    # Bottom right of the main screen's work area, slot 0 in the corner, then leftwards; never activated.
    hwnd = ProcessWindow(pid)
    if not hwnd:
        return False
    work = wt.RECT()
    u32.SystemParametersInfoW(0x0030, 0, ctypes.byref(work), 0)  # SPI_GETWORKAREA
    r = wt.RECT()
    u32.GetWindowRect(hwnd, ctypes.byref(r))
    w, h = r.right - r.left, r.bottom - r.top
    row, col = (LANE - 1) % 4 if LANE else 0, 2 * ((LANE - 1) // 4) if LANE else 0
    x, y = work.right - (col + slot + 1) * w, work.bottom - h * (row + 1)
    if (r.left, r.top) != (x, y):
        u32.SetWindowPos(hwnd, HWND_BOTTOM, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE)
    return True


def KeepPlaced(proc, slot, seconds=120):
    # The game moves its window once its renderer is up (seconds after the window appears): put it back.
    def run():
        end = time.time() + seconds
        while time.time() < end and proc.poll() is None:
            try:
                PlaceSmall(proc.pid, slot)
            except Exception:
                pass
            time.sleep(0.5)
    threading.Thread(target=run, daemon=True).start()


class Game:
    def __init__(self, folder, pipe_name='pipe.txt', extra_args=None):
        self.folder = folder
        self.exe = os.path.join(folder, 'GoldenEye 007.exe')
        self.pipe = os.path.join(folder, pipe_name)
        self.extra = extra_args or []
        self.proc = None
        self.h = None

    def start(self):
        open(self.pipe, 'w').close()
        fg = u32.GetForegroundWindow()
        args = [self.exe, '--ge_debug_input_file=' + self.pipe] + self.extra
        if SMALL:
            args += ['--ge_window_width=%d' % SMALL_W, '--ge_window_height=%d' % SMALL_H]
        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 4  # SW_SHOWNOACTIVATE
        self.proc = subprocess.Popen(args, cwd=self.folder, startupinfo=si, creationflags=0x4000)
        name = os.path.basename(os.path.normpath(self.folder))
        slot = ord(name[-1].upper()) - ord('A') if name.upper().startswith('COOP') else 0
        # give focus back to whatever the user had in front, and put the window in its corner
        placed = not SMALL
        for _ in range(60):
            time.sleep(0.2)
            if u32.GetForegroundWindow() != fg:
                u32.SetForegroundWindow(fg)
            if not placed:
                placed = PlaceSmall(self.proc.pid, slot)
            if placed and u32.GetForegroundWindow() == fg:
                break
        self.slot = slot
        if SMALL:
            KeepPlaced(self.proc, slot)
        self.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, self.proc.pid)
        self.base = None
        return self

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def send(self, *words):
        with open(self.pipe, 'a') as f:
            for w in words:
                f.write(w + '\n')

    def read(self, addr, n):
        buf = ctypes.create_string_buffer(n)
        got = ctypes.c_size_t(0)
        if getattr(self, 'base', None) is None:
            self.base = GuestBase(self.h)
        ok = k32.ReadProcessMemory(self.h, ctypes.c_void_p((self.base or HOST_BASE) + addr), buf, n,
                                   ctypes.byref(got))
        if not ok:
            return None
        return buf.raw[:got.value]

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack('>I', b)[0] if b else None

    def s32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack('>i', b)[0] if b else None

    def f32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack('>f', b)[0] if b else None

    def u8(self, addr):
        b = self.read(addr, 1)
        return b[0] if b else None

    def wait_for(self, fn, timeout=60, step=0.1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if not self.alive():
                return None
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
            except Exception:
                self.proc.kill()
        if self.h:
            k32.CloseHandle(self.h)
            self.h = None


def players(g):
    out = []
    for i in range(4):
        p = g.u32(0x830CC800 + 4 * i)
        out.append(p)
    return out


def attach(folder, pid, pipe_name='pipe.txt'):
    g = Game(folder, pipe_name=pipe_name)

    class P:
        pass
    g.proc = None
    g.pid = pid
    g.h = k32.OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, False, pid)
    g.base = None

    def alive():  # still running (exit code STILL_ACTIVE)
        code = wt.DWORD(0)
        return bool(g.h) and bool(k32.GetExitCodeProcess(g.h, ctypes.byref(code))) and code.value == 259
    g.alive = alive
    return g


def find_pid(folder):
    import subprocess
    exe = os.path.normcase(os.path.abspath(os.path.join(folder, 'GoldenEye 007.exe')))
    out = subprocess.check_output(['powershell', '-NoProfile', '-Command',
                                   "Get-Process -Name 'GoldenEye 007' -ErrorAction SilentlyContinue | ForEach-Object { \"$($_.Id)|$($_.Path)\" }"]).decode()
    for line in out.splitlines():
        if '|' in line:
            pid, path = line.split('|', 1)
            if os.path.normcase(path.strip()) == exe:
                return int(pid)
    return None
