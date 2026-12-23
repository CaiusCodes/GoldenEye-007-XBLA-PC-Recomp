# The Deck's half of a match between two machines (twopc.py on the PC starts it over SSH): one game copy, driven
# by lines on stdin. Usage: deckserve.py <copy folder> [game args...]
#   r <hex address> <n>  -> the bytes as hex, or -      s <line for the game's pipe>  -> ok
#   a -> 1 or 0 (still running)      l <n> <text> -> the log's last n lines with that text (JSON)      q -> stops it
import glob, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rig

g = rig.Game(sys.argv[1], extra_args=sys.argv[2:]).start()


def answer(line):
    what, _, rest = line.partition(' ')
    if what == 'r':
        addr, n = rest.split()
        b = g.read(int(addr, 16), int(n))
        return b.hex() if b else '-'
    if what == 's':
        g.send(rest)
        return 'ok'
    if what == 'a':
        return '1' if g.alive() else '0'
    if what == 'l':
        n, _, text = rest.partition(' ')
        logs = sorted(glob.glob(g.folder + '/logs/*.log'), key=os.path.getmtime)
        lines = [x.rstrip('\n') for x in open(logs[-1], encoding='utf-8', errors='replace') if text in x] if logs else []
        return json.dumps(lines[-int(n):])
    return '?'


try:
    print('up', flush=True)
    for line in sys.stdin:
        line = line.rstrip('\r\n')
        if line == 'q':
            break
        print(answer(line), flush=True)
finally:
    g.stop()
