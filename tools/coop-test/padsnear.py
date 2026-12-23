# Pads and props near player 0's start: padsnear.py <folder> [radius]
import sys, os, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid
f = sys.argv[1]; R = float(sys.argv[2]) if len(sys.argv) > 2 else 400
g = attach(f, find_pid(f))
first = g.u32(0x82F1F150)
x0, y0, z0 = (g.f32(first + o) for o in (0, 4, 8))
print('start pad %08X (%.0f, %.0f, %.0f) look (%.2f, %.2f) tile %08X' % (first, x0, y0, z0, g.f32(first + 24), g.f32(first + 32), g.u32(first + 40)))
pads = g.u32(0x82F303B8)
for k in range(4000):
    p = pads + 44 * k
    if g.u32(p + 36) == 0: break
    x, y, z = (g.f32(p + o) for o in (0, 4, 8))
    d = math.hypot(x - x0, z - z0)
    if d < R: print(' pad %d (%.0f, %.0f, %.0f) d %.0f dy %.0f tile %08X' % (k, x, y, z, d, y - y0, g.u32(p + 40)))
prop = g.u32(0x82F3038C); n = 0
while prop and n < 3000:
    t = g.u8(prop); x, y, z = (g.f32(prop + o) for o in (12, 16, 20))
    d = math.hypot(x - x0, z - z0)
    if d < 200 and t != 6: print(' prop %08X type %d (%.0f, %.0f, %.0f) d %.0f obj %08X' % (prop, t, x, y, z, d, g.u32(prop + 4)))
    prop = g.u32(prop + 40); n += 1
