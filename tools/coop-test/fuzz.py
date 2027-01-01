# Bad co-op packets at a running two-copy match (host 127.0.0.5, guest 127.0.0.6, co-op port 41007, stage
# given; the protocol's version is read from src/ge_coop_net.cpp): junk, cut-short and out-of-range packets from an
# outsider address and from the host's address on another port, and a fake player registering with the host.
# Afterwards: both copies alive, guards still matching, and each log's "refused" count (0 would mean that the
# packets never got as far as the checks). Usage: fuzz.py <stage> <host folder> <guest folder>
# GE_FUZZ_HOST, GE_FUZZ_GUEST: other addresses.
import sys, os, time, socket, struct, random, glob, re, math
sys.path.insert(0, os.path.dirname(__file__))
from rig import attach, find_pid

stage = int(sys.argv[1])
hf, gf = sys.argv[2], sys.argv[3]
h, g = attach(hf, find_pid(hf)), attach(gf, find_pid(gf))
PORT = 41007
HOST = (os.environ.get('GE_FUZZ_HOST', '127.0.0.5'), PORT)
GUEST = (os.environ.get('GE_FUZZ_GUEST', '127.0.0.6'), PORT)
SRC = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'ge_coop_net.cpp'), encoding='utf-8').read()
VERSION = int(re.search(r'constexpr uint8_t kVersion = (\d+);', SRC).group(1))
TYPES = max(int(n) for n in re.findall(r'\bk[A-Z][A-Za-z]+ = (\d+)', re.search(r'enum : uint8_t \{ kHello.*?\};', SRC, re.S).group(0))) + 1
rng = random.Random(1219)


host_run = 0  # the host's number for this run of the mission: without it a packet is refused as a late one


def hdr(type_, count, version=VERSION, magic=b'GECO', frame=999999, st=None):
    return magic + struct.pack('<BBHIIHH', version, type_, count, frame, stage if st is None else st, 4321, host_run)


def sock(addr):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((addr, 0))
    return s


out_s = sock(HOST[0].rsplit('.', 1)[0] + '.99')  # not in the match
spoof = sock(HOST[0])                            # the host's address, another port
sent = 0


def send(s, data, to):
    global sent
    s.sendto(data, to)
    sent += 1


# 0. the host answers a HELLO of another version, with its run in the header
out_s.settimeout(3)
try:
    send(out_s, hdr(1, 1, version=9), HOST)
    host_run = struct.unpack('<H', out_s.recv(64)[16:18])[0]
except (socket.timeout, ConnectionResetError):
    print('the host did not answer (is a match running at %s?)' % HOST[0])
print('protocol', VERSION, 'host run', host_run)
# 1. junk of every size
for _ in range(300):
    n = rng.randint(0, 1400)
    data = bytes(rng.getrandbits(8) for _ in range(n))
    send(out_s, data, rng.choice((HOST, GUEST)))
# 2. right magic, wrong version / old stage
for t in range(1, TYPES):
    send(out_s, hdr(t, 4, version=VERSION - 1) + bytes(400), HOST)
    send(out_s, hdr(t, 4, st=stage + 1) + bytes(400), GUEST)
# 3. counts larger than the packet holds
for t in range(1, TYPES):
    send(out_s, hdr(t, 60000) + bytes(64), HOST)
    send(spoof, hdr(t, 60000) + bytes(64), GUEST)
# 4. guard updates with bad props, from an outsider and from the host's address on another port
GE = int(re.search(r'sizeof\(GuardEntry\) == (\d+)', SRC).group(1))
for bad in (0, 0x10, 0x7FFFFFF0, 0xFFFFFFF0, 0x82000000):
    entry = struct.pack('<II', bad, 0) + bytes(GE - 8)
    send(out_s, hdr(3, 4) + entry * 4, GUEST)
    send(spoof, hdr(3, 4) + entry * 4, GUEST)
# 5. hits and object reports at the host from an address that never said HELLO
hit = struct.pack('<IIIiii', 1, 0x82000000, 0, 1, 1, 1) + bytes([1, 0, 0, 0]) + bytes(12)
send(out_s, hdr(4, 1) + hit, HOST)
send(out_s, hdr(8, 1) + bytes(12), HOST)
# 6. HELLO with a bad player number, as player 3 (not in a 2-player match) and as player 1 (the guest's:
# a takeover), then hits on non-guards as player 3 and as player 1 from that address
send(out_s, hdr(1, 200), HOST)
send(out_s, hdr(1, 3), HOST)
send(out_s, hdr(1, 1), HOST)
time.sleep(0.3)
for seq, prop in enumerate((0x82000000, 0x83FFFFF0, 0x10, 0xFFFFFFF0), 100):
    send(out_s, hdr(4, 1) + struct.pack('<IIIiii', seq, prop, 0, 1, 1, 1) + bytes([3, 0, 0, 0]) + bytes(12), HOST)
    send(out_s, hdr(4, 1) + struct.pack('<IIIiii', seq, prop, 0, 1, 1, 1) + bytes([1, 0, 0, 0]) + bytes(12), HOST)
obj_hit = struct.pack('<IIfi', 7, 0x82000000, float('nan'), 1) + bytes([3, 0, 0, 0]) + bytes(12)
send(out_s, hdr(9, 1) + obj_hit, HOST)
print('sent', sent, 'bad packets')
time.sleep(12)  # past the next 10 s network log line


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


a, b = guards(h), guards(g)
used, odd = set(), 0
for body, p in a:
    best = min(((math.dist(p, q), i) for i, (b2, q) in enumerate(b) if b2 == body and i not in used), default=None)
    if best is None or best[0] > 60:
        odd += 1
    else:
        used.add(best[1])
for name, f in (('host', hf), ('guest', gf)):
    log = sorted(glob.glob(os.path.join(f, 'logs', '*.log')), key=os.path.getmtime)[-1]
    text = open(log, encoding='utf-8', errors='replace').read()
    refused = re.findall(r'vehicles, (\d+) refused', text)
    print(name, 'refused', refused[-1] if refused else '?', 'crashed', 'Game crashed' in text,
          'joined', re.findall(r'player \d+ joined from [0-9.]+', text), 'joins refused',
          re.findall(r'join as player \d+ from [0-9.]+ refused', text))
print('guards host %d guest %d unmatched %d; running %s %s' % (len(a), len(b), odd, find_pid(hf) is not None,
                                                             find_pid(gf) is not None))
