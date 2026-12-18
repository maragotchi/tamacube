"""Data reads of the ROM while a screen is drawn: runs of consecutive bytes (strings, tables). python trace_text.py <rom> <keys/waits...> -- the log covers the last step."""
import sys, ctypes, os
ROM = sys.argv[1]; steps = sys.argv[2:]
d = ctypes.CDLL(os.path.abspath('ura_trace.dll')); data = open(ROM, 'rb').read()
d.t_init(data, len(data), 20_000_000); d.t_buf.restype = ctypes.POINTER(ctypes.c_uint32)
def secs(t):
    for _ in range(int(t * 1000)): d.t_run(1000)
for i, k in enumerate(steps):
    if i == len(steps) - 1: d.t_log(1)
    if k[0] == 'w': secs(float(k[1:]))
    else: d.t_keys({'a': 1, 'b': 2, 'c': 4}[k]); secs(0.15); d.t_keys(0); secs(0.6)
d.t_log(0); n = d.t_count(); b = d.t_buf()
offs = [b[i] for i in range(n)]
# runs of consecutive offsets, in first-seen order, distinct
runs = []; seen = set(); cur = []
for o in offs:
    if cur and o == cur[-1] + 1: cur.append(o); continue
    if len(cur) >= 4 and cur[0] not in seen: runs.append(cur); seen.add(cur[0])
    cur = [o]
print(n, 'reads')
for r in runs[:80]:
    print('%06X len %3d: %s' % (r[0], len(r), data[r[0]:r[0] + min(len(r), 24)].hex(' ')))
# all bytes read, merged into ranges
s = sorted(set(offs)); rng = []
for o in s:
    if rng and o <= rng[-1][1] + 2: rng[-1][1] = o
    else: rng.append([o, o])
print('ranges:')
for a, z in rng: print('  %06X-%06X (%d)' % (a, z, z - a + 1))
