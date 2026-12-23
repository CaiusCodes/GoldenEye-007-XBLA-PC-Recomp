# roomlist.py <M> [<M> ...]: the game's lists of the props in each room, on every copy of a lane.
# An entry whose prop is not in use, or no longer has that room among its own (+48), is left over:
# bullets and thrown things test it, and once its model is given back the game reads address 0x10.
import sys, struct, glob, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rig import *

def scan(g):
    first, chunks = g.u32(0x82F2F6FC), g.u32(0x82F2F6F4)
    if not first or not chunks: return None
    s16 = lambda a: struct.unpack('>h', g.read(a, 2))[0]
    active, p, n = set(), g.u32(0x82F3038C), 0
    while p and n < 4000: active.add(p); p = g.u32(p + 40); n += 1
    def tops(p):
        for _ in range(8):
            q = g.u32(p + 32)
            if not q: return p
            p = q
        return p
    left, total, seen = [], 0, set()
    for room in range(256):
        c, k = s16(first + 2 * room), 0
        if c in seen: break  # past the level's last room
        if c >= 0: seen.add(c)
        while c >= 0 and k < 64:
            row = g.read(chunks + 32 * c, 32)
            if row is None: break  # past the level's last room
            row = struct.unpack('>16h', row)
            for v in row[:15]:
                if v < 0 or v > 2000: continue
                total += 1
                prop = 0x82F1FCF0 + 80 * v
                own = g.read(prop + 48, 8); own = list(own[:own.index(255)]) if 255 in own else list(own)
                why = ('not in use' if prop not in active and tops(prop) not in active else '') + (' own rooms %s' % own if room not in own else '')
                if why:
                    thing = g.u32(prop + 8); t = g.u8(prop)
                    m = g.u32(thing + (28 if t in (3, 6) else 20)) if thing else 0
                    left.append((room, '%08X' % prop, 'type %d' % t, 'model %08X file %08X' % (m or 0, (g.u32(m + 8) or 0) if m else 0), why.strip()))
            c, k = row[15], k + 1
    return total, left

if __name__ == '__main__':
    for m in sys.argv[1:]:
        for folder in ('COOPA', 'COOPB', 'COOPC', 'COOPD'):
            d = os.path.join(m, folder)
            if not os.path.isdir(d): continue
            pid = find_pid(d)
            if not pid: continue
            try: r = scan(attach(d, pid))
            except Exception as e: print(m[-6:], folder, 'not readable', e); continue
            if not r: print(m[-6:], folder, 'no level'); continue
            print(m[-6:], folder, 'entries', r[0], 'left over', len(r[1])); [print('    room %d prop %s %s %s %s' % x) for x in r[1][:12]]
