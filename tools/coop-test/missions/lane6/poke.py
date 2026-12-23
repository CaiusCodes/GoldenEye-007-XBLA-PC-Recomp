# Write guest memory of a running test copy (tests only).
import ctypes, struct, sys
sys.path.insert(0, sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith('-') else '.')
k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.OpenProcess.restype = ctypes.c_void_p
k32.WriteProcessMemory.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                   ctypes.POINTER(ctypes.c_size_t)]


class Poker:
    def __init__(self, game):
        self.g = game
        self.h = k32.OpenProcess(0x0008 | 0x0020 | 0x0010 | 0x0400, False, game.pid if hasattr(game, 'pid') else game.proc.pid)
        if game.read(0, 0) is None and getattr(game, 'base', None) is None:
            pass

    def write(self, addr, data):
        if getattr(self.g, 'base', None) is None:
            self.g.read(0x82000000, 4)
        got = ctypes.c_size_t(0)
        return k32.WriteProcessMemory(self.h, ctypes.c_void_p(self.g.base + addr), data, len(data), ctypes.byref(got))

    def w32(self, addr, v):
        return self.write(addr, struct.pack('>I', v & 0xFFFFFFFF))

    def wf(self, addr, v):
        return self.write(addr, struct.pack('>f', v))
