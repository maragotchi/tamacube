"""Random key walk on the trace core; collects every ROM data byte read (to find table-driven text). python explore_reads.py <rom> <seconds> <seed> <out.json>"""
import ctypes, sys, random, json, os
d = ctypes.CDLL(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ura_trace.dll'))
d.t_count.restype = ctypes.c_uint32; d.t_buf.restype = ctypes.POINTER(ctypes.c_uint32)
r = open(sys.argv[1], 'rb').read(); d.t_init(r, len(r), 4000000)
seen = set(); rnd = random.Random(int(sys.argv[3]))
def run(sec):
    n = int(sec * 1e6)
    while n > 0:
        k = min(n, 20000); d.t_log(1); d.t_run(k); n -= k
        c = d.t_count(); b = d.t_buf(); seen.update(b[i] for i in range(c))
run(4)
for k in [1,2,2,2,2,2,2]: d.t_keys(k); run(.15); d.t_keys(0); run(.6)
run(2)
for k in [2,2,2]: d.t_keys(k); run(.15); d.t_keys(0); run(.6)
run(142)
t = 0; T = float(sys.argv[2])
while t < T:
    k = rnd.choice([1,1,2,2,2,4,4,0]); d.t_keys(k); run(.15); d.t_keys(0); w = rnd.choice([.4,.8,1.5,3]); run(w); t += .15 + w
json.dump(sorted(seen), open(sys.argv[4], 'w'))
print(len(seen))
