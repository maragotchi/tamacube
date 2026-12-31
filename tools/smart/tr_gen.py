"""Ahead-of-time translator: Tamagotchi Smart firmware (u'nSP) -> C, driven by execution coverage.

Reads the ROM and one or more coverage files (numpy: instruction address -> execution count, from an interpreter built with -DUNSP_COV) and writes
smart_tr_gen.inc (the entry table the interpreter uses, and a few ROM words as a check), smart_tr_head.h and smart_tr_0.c, smart_tr_1.c, ...

The game was built by a simple compiler: every value lives in the stack frame, every pointer is put together again for each access, and the flags are
set all the time and hardly ever looked at. So the translator works on the program, not on single instructions:
  * what is live: flags, registers and the data segment that nothing reads afterwards are not computed (over the whole program, through calls);
  * the stack: where sp and bp stand is known at every instruction, so a local variable is one load from internal RAM, whatever bp is moved to in between;
  * far pointers: an add / add-with-carry pair is one 32-bit addition, and stays one number until the access;
  * the clock is a counter in a register (`left`), charged once per stretch of code.
What it does not take (code never seen running, writes to the pc, reti, the host's own routines) goes back to the interpreter, which carries on from
there. `verify` builds (-DUNSP_TRVERIFY) replay every translated call in the interpreter and compare memory traffic, registers and cycles.

usage: python tr_gen.py rom.bin out.inc --cov a.npz[,b.npz...] --hooks smart_lib.h [--nodes N]"""
import argparse, bisect, collections, glob, os, re, struct, sys, time
import numpy as np

ap = argparse.ArgumentParser()
ap.add_argument('rom'); ap.add_argument('out')
ap.add_argument('--cov', required=True, help='comma separated .npz files: weight (float per address: how much an instruction matters) and seen (uint8: it has run)')
ap.add_argument('--hooks', required=True, help="smart_lib.h: the addresses the host replaces are read from its hook list")
ap.add_argument('--nodes', type=int, default=16000, help='the heaviest N instructions go into internal RAM')
ap.add_argument('--cold', type=int, default=0, help='the next N are translated as well, into flash: slower than from RAM, several times faster than the interpreter')
ap.add_argument('--chunk', type=int, default=3500, help='instructions per generated .c file')
ap.add_argument('--only', default='', help='debugging: only functions first..last (by index)')
args = ap.parse_args()
T0 = time.time()

rom = open(args.rom, 'rb').read()[:0x1000000]
W = struct.unpack('<%dH' % (len(rom) // 2), rom); NW = len(W)
BASE = 0x9000; CODE_END = 0xa0000
def word(a):
    i = a - BASE
    return W[i] if 0 <= i < NW else 0xffff
seen = np.zeros(1 << 22, bool); weight = np.zeros(1 << 22)
for f in args.cov.split(','):
    z = np.load(f); seen |= z['seen'] > 0; weight += z['weight']
src = open(args.hooks, encoding='utf-8').read()
m = re.search(r'hooked\[\]\s*=\s*\{([^}]*)\}', src)
HOOKS = {int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', m.group(1))}
HOST_FN = {0x091496, 0x09224f, 0x092436, 0x092470, 0x06010f, 0x078261, 0x07818b, 0x0451c9}          # host routines that always finish the function they replace: called straight from translated code
assert HOST_FN <= HOOKS, 'smart_lib.h no longer hooks %s' % [hex(x) for x in HOST_FN - HOOKS]
import speed_rom                                                                                    # the words that tool changes in a game file: left to the interpreter, which reads what the file has
PATCHED = {a for group in speed_rom.SETS.values() for a, *_ in group}

# ---- what an instruction reads and writes: N Z S C, r1..r4, the data segment (ds), the shift buffer (sb)
F_N, F_Z, F_S, F_C = 1, 2, 4, 8
FLAGS = 15; DS = 256; SB = 512; ALL = 1023
def RB(r): return 16 << (r - 1)                                                                     # r1..r4 -> 16, 32, 64, 128
REGS = 0xf0
COND_USE = {0: F_C, 1: F_C, 2: F_S, 3: F_S, 4: F_Z, 5: F_Z, 6: F_N, 7: F_N, 8: F_Z | F_C, 9: F_Z | F_C, 10: F_Z | F_S, 11: F_Z | F_S, 12: F_N | F_S, 13: F_N | F_S, 14: 0}
ALU_DEF = {0: 15, 1: 15, 2: 15, 3: 15, 4: 15, 6: 3, 8: 3, 9: 3, 0xa: 3, 0xb: 3, 0xc: 3}

class Node:
    __slots__ = ('a', 'op', 'e0', 'len', 'cls', 'target', 'cond', 'use', 'defs', 'ok', 'why', 'op0', 'opa', 'op1', 'opn', 'opb', 'cost')

def decode(a):
    n = Node(); n.a = a; op = n.op = word(a); n.e0 = 0; n.len = 1; n.cls = 'plain'; n.target = None; n.cond = None; n.use = 0; n.defs = 0; n.ok = True; n.why = ''
    n.op0 = op0 = op >> 12; n.opa = opa = (op >> 9) & 7; n.op1 = op1 = (op >> 6) & 7; n.opn = opn = (op >> 3) & 7; n.opb = opb = op & 7; n.cost = 0
    def stub(why): n.ok = False; n.why = why; n.use = ALL; n.defs = 0
    def rd(r):
        if 1 <= r <= 4: n.use |= RB(r)
        elif r in (6, 7): stub('sr / pc as an operand')
    def wr(r):
        if 1 <= r <= 4: n.defs |= RB(r)
        elif r in (6, 7): stub('writes sr / pc')
    if op0 == 0xf:
        g = (op >> 6) & 7
        if g == 0:
            if (op & 0xffc0) == 0xfe00: n.defs = DS; n.cost = 1
            elif (op & 0xf1f8) == 0xf020: n.use = DS; wr(opb); n.cost = 1                             # rs = ds
            elif (op & 0xf1f8) == 0xf028: rd(opb); n.defs |= DS; n.cost = 1                            # ds = rs
            elif (op & 0xf1f8) == 0xf030 and 1 <= opb <= 4: n.use = SB; wr(opb); n.cost = 1; n.cls = 'getfr'
            elif (op & 0xf1f8) == 0xf038 and 1 <= opb <= 4: rd(opb); n.defs = SB; n.cost = 1; n.cls = 'setfr'
            elif (op & 0xf1f8) == 0xf008 and opa < 6 and opb < 6: rd(opa); rd(opb); n.defs = RB(3) | RB(4); n.cost = 13; n.cls = 'plain'
            else: stub('f0')
        elif g == 1:
            if (op & 0xf3c0) == 0xf040: n.cls = 'call'; n.len = 2; n.e0 = word(a + 1); n.target = ((op & 0x3f) << 16) | n.e0; n.cost = 10
            elif (op & 0xf3c0) == 0xf240 and not op & 0x0400 and (op & 0x0800) == 0x0800 * ((op >> 11) & 1): stub('bit op on [a16]'); n.len = 2; n.e0 = word(a + 1)
            else: stub('f1')
        elif g == 2:
            if (op & 0xffc0) == 0xfe80: n.cls = 'goto'; n.len = 2; n.e0 = word(a + 1); n.target = ((op & 0x3f) << 16) | n.e0; n.cost = 6
            else: stub('muls')
        elif g == 3:
            if (op & 0xffc0) == 0xfec0: n.cls = 'gotomr'; n.use = ALL; n.cost = 6
            else: stub('muls')
        elif g == 4:
            if (op & 0xf1f8) == 0xf108 and opa < 6 and opb < 6: rd(opa); rd(opb); n.defs = RB(3) | RB(4); n.cost = 13
            else: stub('f4')
        elif g == 5:
            low = op & 0x7f
            if low in (0x48, 0x49, 0x40, 0x41, 0x4d, 0x4f): n.cls = 'irqop'; n.cost = 1
            elif (low & 0x60) == 0x60 and (low & 7) == 1: n.cls = 'callmr'; n.use = ALL; n.cost = 1
            elif (low & 0x60) == 0x60 and (low & 7) == 4: n.use = RB(4); n.defs = RB(2); n.cost = 1; n.cls = 'exp'
            elif (low & 0x60) == 0x60 and (low & 7) == 3: n.use = RB(2) | RB(3) | RB(4); n.defs = RB(3); n.cost = 1; n.cls = 'divq'
            elif (low & 0x60) == 0x60 and (low & 7) == 5: n.cost = 1; n.cls = 'nop'
            else: stub('f5')
        else:
            if op == 0xff80:
                x = word(a + 1); sel = (x >> 4) & 0x1f; n.len = 3 if sel in (0x04, 0x14, 0x06, 0x16, 0x07, 0x17) else 2
            stub('f6/7')
        return n
    if opa == 7 and op1 < 2 and op0 < 0xf:
        n.cls = 'jmp' if op0 == 14 else 'jcc'; n.cond = op0; n.use = COND_USE.get(op0, 15); n.cost = 4 if op0 == 14 else 3        # (a branch costs 4 taken, 2 not taken: 3)
        imm = op & 0x3f; n.target = (a + 1 + (imm if op1 == 0 else -imm)) & 0x3fffff
        return n
    if op0 == 0xe:
        rd_, rs_ = opa, opb
        if rd_ > 5 or rs_ > 5: stub('exxx'); return n
        if (op & 0xf1c0) == 0xe040: rd(rd_); wr(rd_); n.defs |= F_Z; n.cls = 'bit'                     # bit op on a register, the bit in the opcode
        elif (op & 0xf1c8) == 0xe000: rd(rd_); rd(rs_); wr(rd_); n.defs |= F_Z; n.cls = 'bit'
        elif (op & 0xf1c0) == 0xe180: rd(rd_); n.defs |= F_Z; n.cls = 'bitm'
        elif (op & 0xf1c0) == 0xe1c0: rd(rd_); n.use |= DS; n.defs |= F_Z; n.cls = 'bitm'
        elif (op & 0xf1f8) == 0xe008: rd(rd_); rd(rs_); n.defs = RB(3) | RB(4); n.cost = 12
        elif (op & 0xf188) == 0xe108 and ((op >> 4) & 7) <= 5:
            sh = (op >> 4) & 7; rd(rd_); rd(rs_); n.cls = 'shift'
            if sh in (0, 2, 4): wr(rd_)
            elif sh in (1, 5): n.use |= RB(3); n.defs = RB(3) | RB(4)
            else: n.use |= RB(4); n.defs = RB(3) | RB(4)
        else: stub('exxx')
        return n
    if op == 0x9a98: n.cls = 'reti'; n.use = ALL; n.cost = 8; return n
    lower = (op1 << 4) | op0
    if lower == 0x2d:                                                                               # push opn registers from opa down
        n.cost = 4 + 2 * opn; n.cls = 'push'
        if opb != 0 or opa > 5 or opa - opn + 1 < 0: stub('push')
        else:
            for k in range(opn):
                if opa - k == 0: stub('push sp'); break
                rd(opa - k)
        return n
    if lower == 0x29:                                                                               # pop opn registers from opa + 1 up
        n.cost = 4 + 2 * opn; n.cls = 'pop'; last = opa + opn
        if opb != 0 or last > 7 or opn == 0: stub('pop')
        elif last == 7:
            n.cls = 'ret'
            if opa + 1 > 6: stub('pop pc only'); n.cls = 'poppc'
            else:
                for r in range(opa + 1, 6): wr(r)
                n.defs |= FLAGS | DS
        elif last == 6: stub('pop sr')
        else:
            for r in range(opa + 1, last + 1): wr(r)
        return n
    if op0 not in ALU_DEF and op0 != 0xd: stub('alu'); return n
    n.cost = {0: 6, 1: 2, 3: 6, 4: {0: 3, 1: 4, 2: 7, 3: 7}.get(opn, 3), 5: 3, 6: 3, 7: 5}[op1] if op1 != 2 else 0
    if op1 == 2: stub('op1=2'); return n
    if op1 == 4 and opn in (1, 2, 3): n.len = 2; n.e0 = word(a + 1)
    if opa > 5: stub('opa'); return n
    if op1 in (3, 4, 5, 6) and opb > 5: stub('opb'); return n
    store = op0 == 0xd
    if store and (op1 in (1, 5, 6) or (op1 == 4 and opn not in (2, 3))): stub('store form'); return n
    three = op1 == 4 and opn in (1, 2)                                                              # rd = rs op x
    if store:
        rd(opb if op1 == 4 else opa)
        if op1 == 3: rd(opb)
    else:
        if op1 == 4 and opn == 3: rd(opa); rd(opb)                                                  # [a16] = rs op rd
        else:
            if three: (rd(opb) if op0 not in (9, 6) else None)
            elif op0 not in (9, 6): rd(opa)
            if op1 in (3, 5, 6) or (op1 == 4 and (opn == 0 or opn >= 4)): rd(opb)
            if op0 not in (4, 0xc): wr(opa)
        n.defs |= ALU_DEF[op0]
        if op0 in (1, 3): n.use |= F_C
    if op1 == 3:
        if opn & 3: wr(opb)
        if opn & 4: n.use |= DS; n.defs |= (DS if opn & 3 else 0)
    if op1 in (5, 6) or (op1 == 4 and opn >= 4): n.defs |= SB; n.use |= SB                            # (sb goes in too: a shift by less than 4 keeps some of it, rol / ror read it)
    return n

# ---- the program: everything reachable from code that has run, both ways at every branch
P = {}
def node(a):
    n = P.get(a)
    if n is None: n = P[a] = decode(a)
    return n
def nxt(n): return n.a + n.len
def inside(n):
    """where the function goes on after n (a call: where it returns to)"""
    if n.cls in ('jcc',): return [nxt(n), n.target]
    if n.cls in ('jmp', 'goto'): return [n.target]
    if n.cls in ('ret', 'reti', 'gotomr', 'poppc'): return []
    return [nxt(n)]
covered = [int(a) for a in np.nonzero(seen)[0] if BASE <= a < CODE_END]
work = collections.deque(covered)
for a in covered: node(a)
while work:
    n = P[work.popleft()]
    for t in inside(n) + ([n.target] if n.cls == 'call' else []):
        if BASE <= t < CODE_END and t not in P: node(t); work.append(t)
print('program: %d instructions (%d seen running)  %.1f s' % (len(P), len(covered), time.time() - T0))

preds = collections.defaultdict(list)
for a, n in P.items():
    for t in inside(n): preds[t].append(a)
call_sites = collections.defaultdict(list)
for a, n in P.items():
    if n.cls == 'call': call_sites[n.target].append(a)
core = set(P)
# code that never ran while the coverage was taken may call the same functions and look at more of what they return: find every such call (a call to an address known as a function's start)
quiet_sites = collections.defaultdict(list); more = collections.deque()
for a in range(BASE, CODE_END):
    op = word(a)
    if (op & 0xf3c0) == 0xf040 and a not in P:
        t = ((op & 0x3f) << 16) | word(a + 1)
        if t in call_sites: quiet_sites[t].append(a); more.append(a)
for a in more: node(a)
nq = len(more)
while more:
    n = P[more.popleft()]
    for t in inside(n) + ([n.target] if n.cls == 'call' else []):
        if BASE <= t < CODE_END and t not in P: node(t); more.append(t)
indirect_returns = [nxt(n) for n in P.values() if n.cls == 'callmr']
print('%d more calls found in code that never ran; %d instructions looked at;  %.1f s' % (nq, len(P), time.time() - T0))
VEC = [word(0xfff0 + k) for k in range(5, 16)]
seen_set = set(covered)
orphans = {a for a in covered if not preds[a] and a not in call_sites}             # reached by a jump table, an indirect call or an interrupt
for a, n in P.items():
    if n.cls == 'call' and a not in core: quiet_sites[n.target].append(a)
starts = sorted({t for t in call_sites if t in P} | orphans)
all_starts = sorted(set(starts) | {t for t in quiet_sites if t in P})

# ---- the stack: where sp and bp stand (words from the sp the function was entered with); None: unknown
def s16(v): return v - 0x10000 if v & 0x8000 else v
BAD = 'bad'
def step(n, st):
    """the state after n, BAD when sp is lost"""
    so, bo = st
    if n.cls == 'push' and n.ok: return (so - n.opn, bo)
    if n.cls in ('pop', 'ret') and n.ok: return (so + n.opn, None if n.opa + 1 <= 5 <= n.opa + n.opn else bo)
    if n.cls in ('push', 'pop', 'ret'): return BAD
    if n.op0 < 0xe and n.cls == 'plain' and n.opa in (0, 5) and n.op0 not in (4, 0xc, 0xd) and not (n.op1 == 4 and n.opn == 3):
        v = None
        base = {0: so, 5: bo}
        if n.op1 == 1 and n.op0 in (0, 2): v = base[n.opa]; k = n.op & 0x3f
        elif n.op1 == 4 and n.opn == 1 and n.opb in (0, 5) and n.op0 in (0, 2): v = base[n.opb]; k = s16(n.e0)
        elif n.op1 == 4 and n.opn == 0 and n.opb in (0, 5) and n.op0 == 9: v = base[n.opb]; k = 0
        if v is not None: v = v + (k if n.op0 != 2 else -k)
        if n.opa == 0: return (v, bo) if v is not None else BAD
        return (so, v)
    if n.op0 < 0xe and n.cls == 'plain' and n.op1 == 3 and n.opb in (0, 5) and n.opn & 3:
        d = -1 if n.opn & 3 == 1 else 1
        return (so + d, bo) if n.opb == 0 else (so, None if bo is None else bo + d)
    return st
state = {}
def spread(a, st):
    q = [(a, st)]
    while q:
        a, st = q.pop()
        if a not in P: continue
        if a in state:
            old = state[a]
            if old == st or old == BAD: continue
            if st != BAD and old[0] == st[0]: st = (st[0], None)                                    # bp differs: unknown from here on
            else: st = BAD
            if old == st: continue
        state[a] = st; n = P[a]
        o = BAD if st == BAD else step(n, st)
        for t in inside(n): q.append((t, o))
for s in sorted(t for t in call_sites if t in P): spread(s, (0, None))
fstarts = sorted(t for t in call_sites if t in P)
def leaps(x):
    """a jump through a table: goto mr, or the address pushed and 'returned' to"""
    n = P[x]; st = state.get(x, BAD)
    if st == BAD: return None
    if n.cls == 'gotomr': return st
    if n.cls == 'ret' and n.ok and n.opa == 5 and n.opn == 2:
        o = step(n, st)
        return o if o != BAD and o[0] != 2 else None
    return None
jumpers = sorted(a for a in P if P[a].cls in ('gotomr', 'ret'))
switch_of = {}; to_switch = collections.defaultdict(list)                                           # a switch's target: the jump that goes there
for a in sorted(orphans):
    if a in state: continue
    i = bisect.bisect_right(fstarts, a) - 1; got = None
    if i >= 0:
        k = bisect.bisect_left(jumpers, a) - 1
        while k >= 0 and jumpers[k] >= fstarts[i]:
            got = leaps(jumpers[k])
            if got: break
            k -= 1
    if got: switch_of[a] = jumpers[k]; to_switch[jumpers[k]].append(a)
    spread(a, got if got else (0, None))                                                             # (anything else starts a function, or is an interrupt)
switches = {a for a in P if P[a].cls == 'ret' and leaps(a)}
for a in sorted(switches):
    i = bisect.bisect_right(fstarts, a) - 1
    if i < 0: continue
    lo_, hi_ = fstarts[i], fstarts[i + 1] if i + 1 < len(fstarts) else CODE_END
    # the constants loaded shortly before: a table's address is a 16-bit one and a small one, into two registers next to each other
    x = max(lo_, a - 40); K = []
    while x < a:
        n = P.get(x)
        if n is None: x += 1; continue
        if n.op0 == 9 and n.cls == 'plain' and ((n.op1 == 4 and n.opn == 1) or n.op1 == 1): K.append((x, n.opa, n.e0 if n.op1 == 4 else n.op & 0x3f, n.op1))
        x = nxt(n)
    st = step(P[a], state[a])
    for (x, r, v, f), (y, q, w, g) in zip(K, K[1:]):
        if f != 4 or q == r or w > 0x3f: continue
        tb = (w << 16) | v; k = 0
        while k < 400:
            t = (word(tb + 2 * k + 1) << 16) | word(tb + 2 * k)
            if not (lo_ <= t < hi_) or word(tb + 2 * k + 1) > 0x3f: break
            if t in P and t in seen_set and state.get(t) == st and t not in to_switch[a]: to_switch[a].append(t)
            k += 1
print('stack known for %d instructions, lost for %d;  %.1f s' % (sum(1 for v in state.values() if v != BAD), sum(1 for v in state.values() if v == BAD), time.time() - T0))

# ---- which function a ret belongs to
ret_sites = collections.defaultdict(set)                                                             # ret -> return addresses it may go to
fn_nodes = {}
for s in all_starts:
    st = [s]; got = {s}
    while st:
        for t in inside(P[st.pop()]):
            if t in P and t not in got: got.add(t); st.append(t)
    fn_nodes[s] = got
    back = [nxt(P[c]) for c in set(call_sites.get(s, ())) | set(quiet_sites.get(s, ()))]
    for a in got:
        if P[a].cls == 'ret' and a not in switches:
            ret_sites[a].update(back)
            if s in orphans or not back: ret_sites[a].add(-1)
# ---- liveness over the whole program
live = {a: 0 for a in P}
dep = collections.defaultdict(set)                                                                   # x -> whose liveness depends on x's
for a, n in P.items():
    for t in inside(n): dep[t].add(a)
    if n.cls == 'call': dep[n.target].add(a)
    if n.cls == 'ret' and a not in switches:
        for t in ret_sites[a]: dep[t].add(a)
ind_live = 0
def after(n):
    """what is live once n is done"""
    if n.a in switches: return ALL & ~(FLAGS | DS)                                                  # flags and ds come off the stack
    if n.cls == 'ret':
        o = ind_live
        for t in ret_sites[n.a]:
            if t in live: o |= live[t]
        return o & ~(FLAGS | DS)
    if n.cls in ('reti', 'gotomr', 'poppc'): return ALL
    if n.cls == 'callmr': return ALL
    if n.cls == 'call':
        back = live.get(nxt(n), ALL) & (FLAGS | DS)                                                 # flags and ds come back with the return
        return back | (live[n.target] if n.target in live else ALL)
    o = 0
    for t in inside(n): o |= live.get(t, ALL)
    return o
def before(n):
    o = after(n)
    if n.cls == 'call': return o                                                                    # (what the callee leaves in r1..r4 is its business: its own rets account for it)
    if n.op1 in (5, 6) or (n.op1 == 4 and n.opn >= 4):                                               # a shift: the old shift buffer matters only when the new one does, or for rol / ror
        if n.ok and n.cls == 'plain' and n.op0 < 0xe and not (o & SB) and n.op1 != 6: return (o & ~n.defs) | (n.use & ~SB)
    return (o & ~n.defs) | n.use
LEFT = {a for a in P if any(x in PATCHED for x in range(a, a + P[a].len))}; HOOKS |= LEFT
print('left to the interpreter because speed_rom.py may have changed them: %d instructions, %.4f%% of the work' % (len(LEFT), 100 * sum(weight[a] for a in LEFT) / weight.sum()))
while True:
    work = collections.deque(P); inq = set(P)
    while work:
        a = work.popleft(); inq.discard(a)
        li = before(P[a]) if P[a].ok and (a not in HOOKS or a in HOST_FN) else ALL
        if li != live[a]:
            live[a] = li
            for p in dep[a]:
                if p not in inq: inq.add(p); work.append(p)
    il = 0
    for t in indirect_returns: il |= live.get(t, ALL)
    if il == ind_live: break
    ind_live = il
print('live at the return of a function called through a pointer: %x;  %.1f s' % (ind_live, time.time() - T0))

# ---- what is translated
def takes(a):
    n = P[a]
    if not n.ok or a in HOOKS or (a & 0xffff) + n.len > 0x10000: return False
    st = state.get(a, BAD)
    if st == BAD: return False
    o = step(n, st)
    if o == BAD: return False
    if n.cls == 'ret' and o[0] != 2 and a not in switches: return False                              # the return address is not where the caller put it
    lv = after(n)
    if n.op0 < 0xe and n.cls == 'plain' and n.op0 not in (4, 0xc, 0xd) and n.opa in (0, 5) and not (n.op1 == 4 and n.opn == 3):
        if lv & n.defs & FLAGS: return False                                                        # flags of stack arithmetic: never needed
        if n.opa == 5 and o[1] is None and n.op0 not in (0, 2, 8, 9, 0xa, 0xb): return False
    if n.op0 < 0xe and n.cls == 'plain' and n.op1 == 3 and n.opb in (0, 5) and n.opn & 7: return False
    if n.cls in ('bit', 'bitm', 'shift') and (n.opa in (0, 5) or (n.opb in (0, 5) and (n.op & 0xf1c0) not in (0xe040, 0xe180, 0xe1c0)) or (n.op & 0xf1c0 in (0xe040, 0xe180, 0xe1c0) and n.opa in (0, 5))): return False
    if n.op0 == 0xf and n.cls == 'plain' and (n.opb in (0, 5) and (n.op & 0xffc0) != 0xfe00): return False
    if n.op0 in (0xe, 0xf) and n.cls == 'plain' and (n.op & 0xf1f8) in (0xe008, 0xf008, 0xf108) and (n.opa in (0, 5) or n.opb in (0, 5)): return False
    return True
can = [a for a in covered if weight[a] > 0 and takes(a)]
can.sort(key=lambda a: (-weight[a], a))
HOT = set(can[:args.nodes]); T = set(can[:args.nodes + args.cold])
tot = sum(weight[a] for a in covered)
no = collections.Counter()
for a in covered:
    if a not in T: no[P[a].why if not P[a].ok else 'the host\'s' if a in HOOKS else 'stack' if state.get(a, BAD) == BAD else 'form' if not takes(a) else 'too rare'] += weight[a]
print('translated: %d instructions (%d for internal RAM), %.2f%% of the work (%.2f%% in internal RAM); left out: %s' % (len(T), len(HOT), 100 * sum(weight[a] for a in T) / tot, 100 * sum(weight[a] for a in HOT) / tot, ', '.join('%s %.2f%%' % (k, 100 * v / tot) for k, v in no.most_common(9))))

# ---- functions: connected stretches
parent = {a: a for a in T}
def find(x):
    while parent[x] != x: parent[x] = parent[parent[x]]; x = parent[x]
    return x
for a in T:
    for t in inside(P[a]):
        if t in T and (t in HOT) == (a in HOT):
            x, y = find(a), find(t)
            if x != y: parent[x] = y
for a in T:
    if a in switches:
        for t in to_switch[a]:
            if t in T and (t in HOT) == (a in HOT) and state[t] == step(P[a], state[a]):
                x, y = find(a), find(t)
                if x != y: parent[x] = y
comps = collections.defaultdict(list)
for a in T: comps[find(a)].append(a)
comps = [sorted(v) for v in comps.values()]
comps.sort(key=lambda c: (-sum(weight[a] for a in c), c[0]))
# ---- entries: where the interpreter may come in
entries = set(); labels = set()
for a in P:
    n = P[a]
    if a in T:
        if n.cls in ('jcc', 'jmp', 'goto') and n.target in T:
            labels.add(n.target)
            if n.target <= a: entries.add(n.target)                                                  # a loop hands back here when its time is up
        if n.cls in ('call', 'callmr', 'irqop', 'setfr') and nxt(n) in T: entries.add(nxt(n))
        if n.cls == 'call' and n.target in T: entries.add(n.target)
        for t in inside(n) + (to_switch[a] if a in switches else []):
            if t in T and find(t) != find(a): entries.add(t)                                         # from code in RAM to code in flash and back
    elif a in seen_set:
        for t in inside(n) + ([n.target] if n.cls == 'call' else []):
            if t in T: entries.add(t)
for a in orphans: entries.add(a)
for t in VEC: entries.add(t)
entries &= T
comp_of = {}; ei_of = {}; ents_of = []
for ci, c in enumerate(comps):
    es = [a for a in c if a in entries]
    es.sort(key=lambda a: (0 if a in call_sites else 1, -weight[a]))                                 # entry 0: the function's start
    if not es: es = [c[0]]; entries.add(c[0])
    for k, a in enumerate(es): ei_of[a] = k
    for a in c: comp_of[a] = ci
    ents_of.append(es)

# ---- C
NOBP = 0x7fff
COND_V = {0: '!fC', 1: 'fC', 2: '!fS', 3: 'fS', 4: '!fZ', 5: 'fZ', 6: '!fN', 7: 'fN', 8: '(!fC || fZ)', 9: '(fC && !fZ)', 10: '(fZ || fS)', 11: '!(fZ || fS)', 12: 'fN == fS', 13: 'fN != fS'}
COND_CMP = {0: 'qa < qb', 1: 'qa >= qb', 2: '(int16_t)qa >= (int16_t)qb', 3: '(int16_t)qa < (int16_t)qb', 4: 'qa != qb', 5: 'qa == qb', 8: 'qa <= qb', 9: 'qa > qb',
            10: '(int16_t)qa <= (int16_t)qb', 11: '(int16_t)qa > (int16_t)qb'}
COND_NZ = {4: 'qr != 0', 5: 'qr == 0', 6: '!(qr & 0x8000)', 7: '(qr & 0x8000)'}
def lbl(a): return 'L%06x' % a

class Fn:
    def __init__(s, ci):
        s.ci = ci; s.nodes = comps[ci]; s.set = set(s.nodes); s.ents = ents_of[ci]; s.out = []; s.exits = []; s.exit_ix = {}; s.exit_live = 0; s.maxp = 0
        lo = 0
        for a in s.nodes:
            st = state[a]; n = P[a]; o = step(n, st)
            lo = min(lo, st[0], o[0], st[0] - 2)
            if st[1] is not None: lo = min(lo, st[1])
            if o[1] is not None: lo = min(lo, o[1])
        s.low = lo - 1
    def ix(s, o): return 'b[%d]' % (o - s.low)
    def pt(s, o): return 'b + %d' % (o - s.low)
    # -- bookkeeping
    def fresh(s): s.sym = {}; s.dsym = None; s.fsrc = None; s.np = 0
    def L(s, t): s.out.append('    ' + t)
    def charge(s):
        if s.pend: s.L('left -= %d; TR_COUNT(%d);' % (s.pend, s.pcount))
        elif s.pcount: s.L('TR_COUNT(%d);' % s.pcount)
        s.pend = s.pcount = 0
    def home(s):
        """c->r[bp] holds the real value whenever somebody else may look"""
        if s.bo is not None and s.hbo != s.bo: s.L('TR_SETBP(%s);' % s.pt(s.bo)); s.hbo = s.bo
    def pair(s, e):
        k = s.np; s.np += 1; s.maxp = max(s.maxp, s.np); s.L('p%d = %s;' % (k, e)); return k
    def exit(s, t, so, live_mask, fl):
        """a goto that hands the machine back to the interpreter at t"""
        key = (t, so, s.pend, s.pcount, fl); i = s.exit_ix.get(key)
        if i is None: i = s.exit_ix[key] = len(s.exits); s.exits.append((t, so, s.pend, fl, live_mask))
        s.exit_live |= live_mask
        fc = ' TR_FLAGS(%s);' % s.flagword(fl) if fl else ''
        return 'TR_COUNT(%d);%s TR_LIVE(0x%x); x = %d; goto XEXIT;' % (s.pcount, fc, live_mask, i)
    @staticmethod
    def flagword(fl): return ' | '.join('(%s << %d)' % (v, b) for m_, v, b in ((F_N, 'fN', 9), (F_Z, 'fZ', 8), (F_S, 'fS', 7), (F_C, 'fC', 6)) if fl & m_) or '0'
    # -- operands
    def val(s, r):
        if 1 <= r <= 4: return 'r%d' % r
        if r == 0: return 'TR_VAL(%s)' % s.pt(s.so)
        return 'TR_VAL(%s)' % s.pt(s.bo) if s.bo is not None else '(c->r[U_BP] & 0xffff)'
    def symof(s, r):
        if 1 <= r <= 4: return s.sym.get(r)
        if r == 0: return ('B', s.so)
        return ('B', s.bo) if s.bo is not None else None
    def put(s, r, e, sy=None): s.L('r%d = %s;' % (r, e)); s.sym[r] = sy
    def stack_ref(s, o):
        return o - s.low >= 0 and o - s.low < 250
    def rd_at(s, sy, e):
        if sy and sy[0] == 'B' and s.stack_ref(sy[1]): return 'TR_LD(%s)' % s.pt(sy[1])
        if sy and sy[0] == 'k': return s.abs_rd(sy[1])
        return 'TR_RD(%s)' % e
    def wr_at(s, sy, e, v):
        if sy and sy[0] == 'B' and s.stack_ref(sy[1]): s.L('TR_ST(%s, %s);' % (s.pt(sy[1]), v))
        elif sy and sy[0] == 'k': s.abs_wr(sy[1], v)
        else: s.L('TR_WR(%s, %s);' % (e, v))
    def abs_rd(s, a): return 'TR_LD(TR_BASE + 0x%x)' % a if a < 0x2800 else ('TR_RDT(0x%x, left - %d)' % (a, s.pend) if a == 0x78ec else 'TR_RD(0x%x)' % a)     # (0x78ec: a timer)
    def abs_wr(s, a, v): s.L('TR_ST(TR_BASE + 0x%x, %s);' % (a, v) if a < 0x2800 else 'TR_WR(0x%x, %s);' % (a, v))
    def far(s, rs):
        """the address ds:[rs] as one number"""
        y = s.sym.get(rs) if 1 <= rs <= 4 else None
        if y and y[0] == 'lo' and s.dsym == ('hi', y[1]): return 'p%d' % y[1]
        if s.dsym == ('k', 0): return s.val(rs)
        return '((ds << 16) | %s)' % s.val(rs)
    def mem3(s, n, store=None):
        """[rs], [rs--], [rs++], [++rs], and the same with ds:. Returns the C expression of the value read (already assigned to v when the pointer moves)"""
        rs = n.opb; how = n.opn & 3
        if n.opn & 4:
            e = s.far(rs)
            if how == 3: k = s.pair('%s + 1' % e); s.moved(rs, k); e = 'p%d' % k
            if store is None: r = 'TR_RD(%s)' % e
            else: s.L('TR_WR(%s, %s);' % (e, store)); r = None
            if how in (1, 2):
                if r: s.L('v = %s;' % r); r = 'v'
                k = s.pair('%s %s 1' % (e, '-' if how == 1 else '+')); s.moved(rs, k)
            return r
        sy = s.symof(rs); e = s.val(rs)
        if how == 3: sy = ('B', sy[1] + 1) if sy and sy[0] == 'B' else None; s.put(rs, 'TR_VAL(%s)' % s.pt(sy[1]) if sy else '(%s + 1) & 0xffff' % e, sy); e = s.val(rs)
        if store is None: r = s.rd_at(sy, e)
        else: s.wr_at(sy, e, store); r = None
        if how in (1, 2):
            if r: s.L('v = %s;' % r); r = 'v'
            d = -1 if how == 1 else 1; sy = ('B', sy[1] + d) if sy and sy[0] == 'B' else None
            s.put(rs, 'TR_VAL(%s)' % s.pt(sy[1]) if sy else '(%s %s 1) & 0xffff' % (e, '-' if d < 0 else '+'), sy)
        return r
    def moved(s, rs, k): s.put(rs, 'p%d & 0xffff' % k, ('lo', k)); s.L('ds = p%d >> 16;' % k); s.dsym = ('hi', k)
    # -- one instruction of the big group
    def flags(s, lv, kind, a='qa', b='qb'):
        """the flags in lv of: add (v = a + b), adc, sub / cmp, sbc, or a plain result (qr)"""
        if not lv: return
        if kind in ('sub',):
            if lv & F_C: s.L('fC = qa >= qb;')
            if lv & F_Z: s.L('fZ = qa == qb;')
            if lv & F_S: s.L('fS = (int16_t)qa < (int16_t)qb;')
            if lv & F_N: s.L('fN = ((qa - qb) >> 15) & 1;')
        elif kind in ('add', 'adc', 'sbc'):
            if lv & F_Z: s.L('fZ = (v & 0xffff) == 0;')
            if lv & F_N: s.L('fN = (v >> 15) & 1;')
            if lv & F_S: s.L('fS = ((v >> 16) ^ ((qa ^ qb) >> 15)) & 1;')
            if lv & F_C: s.L('fC = (v >> 16) & 1;')
        else:
            if lv & F_Z: s.L('fZ = qr == 0;')
            if lv & F_N: s.L('fN = (qr >> 15) & 1;')
    def operand(s, n):
        """the second operand: (C expression, symbol)"""
        o1, on, rs = n.op1, n.opn, n.opb
        if o1 == 0:
            i = n.op & 0x3f
            if s.bo is not None: return s.rd_at(('B', s.bo + i), None), None
            return 'TR_RD((c->r[U_BP] + %d) & 0xffff)' % i, None
        if o1 == 1: return '%d' % (n.op & 0x3f), ('k', n.op & 0x3f)
        if o1 == 3: return s.mem3(n), None
        if o1 == 7: return s.abs_rd(n.op & 0x3f), None
        if o1 == 4:
            if on == 0: return s.val(rs), s.symof(rs)
            if on == 1: return '0x%x' % n.e0, ('k', n.e0)
            if on == 2: return s.abs_rd(n.e0), None
            k = on - 3; x = s.val(rs); sb = after(n) & SB                                          # asr
            if sb: s.L('c->sb = (((%s << 4) | c->sb) >> %d) & 15;' % (x, k));
            return '(((uint32_t)((int32_t)(int16_t)%s >> %d)) & 0xffff)' % (x, k), None
        x = s.val(rs); sb = after(n) & SB
        if o1 == 5:
            if on & 4:
                k = on - 3
                if sb: s.L('c->sb = (((%s << 4) | c->sb) >> %d) & 15;' % (x, k))
                return '(%s >> %d)' % (x, k), None
            k = on + 1
            if sb: s.L('c->sb = ((((c->sb << 16) | %s) << %d) >> 16) & 15;' % (x, k))
            return '((%s << %d) & 0xffff)' % (x, k), None
        s.L('v = (((c->sb << 16) | %s) << 4) | c->sb;' % x)                                         # rol / ror through the shift buffer
        if on & 4: s.L('v >>= %d; c->sb = v & 15;' % (on - 3))
        else: s.L('v <<= %d; c->sb = (v >> 20) & 15;' % (on + 1))
        return '((v >> 4) & 0xffff)', None
    def rem(s, n):
        op0, opa = n.op0, n.opa; lv = after(n) & n.defs & FLAGS
        if op0 == 0xd:
            if n.op1 == 0:
                i = n.op & 0x3f
                if s.bo is not None: s.wr_at(('B', s.bo + i), None, s.val(opa))
                else: s.L('TR_WR((c->r[U_BP] + %d) & 0xffff, %s);' % (i, s.val(opa)))
            elif n.op1 == 3:
                if n.opn & 3 and n.opb == opa: s.L('qr = %s;' % s.val(opa)); s.fsrc = None; s.mem3(n, 'qr')
                else: s.mem3(n, s.val(opa))
            elif n.op1 == 7: s.abs_wr(n.op & 0x3f, s.val(opa))
            else: s.abs_wr(n.e0, s.val(n.opb))
            return
        if opa in (0, 5) and op0 not in (4, 0xc) and not (n.op1 == 4 and n.opn == 3):                 # the stack pointers move: only the bookkeeping does
            so, bo = step(n, (s.so, s.bo))
            if opa == 5 and bo is None:                                                              # bp as an ordinary register (the sound driver does that)
                b_, _ = s.operand(n); a_ = s.val(n.opb) if n.op1 == 4 and n.opn in (1, 2) else s.val(5)
                s.L('c->r[U_BP] = %s;' % {0: '(%s + %s) & 0xffff' % (a_, b_), 2: '(%s - %s) & 0xffff' % (a_, b_), 9: b_, 8: '%s ^ %s' % (a_, b_), 0xa: '%s | %s' % (a_, b_), 0xb: '%s & %s' % (a_, b_)}[op0]); s.bo = None; s.hbo = None; return
            s.so, s.bo = so, bo
            return
        to_mem = n.op1 == 4 and n.opn == 3
        if to_mem: a_, asy = s.val(n.opb), None; b_, bsy = s.val(opa), None
        elif n.op1 == 4 and n.opn in (1, 2): a_, asy = s.val(n.opb), s.symof(n.opb); b_, bsy = s.operand(n)
        else:
            old = n.op1 == 3 and n.opn & 3 and n.opb == opa and op0 != 9
            if old: s.L('qr = %s;' % s.val(opa)); s.fsrc = None
            b_, bsy = s.operand(n); a_, asy = ('qr', None) if old else (s.val(opa), s.symof(opa))
        res = None; rsy = None
        if op0 in (0, 2) and not lv and asy and asy[0] == 'B' and bsy and bsy[0] == 'k':                 # still a place on the stack
            o = asy[1] + (s16(bsy[1]) if op0 == 0 else -s16(bsy[1])); res = 'TR_VAL(%s)' % s.pt(o); rsy = ('B', o)
        elif op0 == 0:
            if lv: s.L('qa = %s; qb = %s; v = qa + qb;' % (a_, b_)); s.flags(lv, 'add'); res = 'v & 0xffff'; s.fsrc = None
            else: res = '(%s + %s) & 0xffff' % (a_, b_)
        elif op0 == 1:
            s.L('qa = %s; qb = %s; v = qa + qb + fC;' % (a_, b_)); s.flags(lv, 'adc'); res = 'v & 0xffff'; s.fsrc = None
        elif op0 in (2, 4):
            if lv or op0 == 4: s.L('qa = %s; qb = %s;' % (a_, b_)); s.flags(lv, 'sub'); res = '(qa - qb) & 0xffff'; s.fsrc = 'cmp'
            else: res = '(%s - %s) & 0xffff' % (a_, b_)
            if op0 == 4: return
        elif op0 == 3:
            s.L('qa = %s; qb = %s ^ 0xffff; v = qa + qb + fC;' % (a_, b_)); s.flags(lv, 'sbc'); res = 'v & 0xffff'; s.fsrc = None
        else:
            e = {6: '(0 - %s) & 0xffff' % b_, 8: '%s ^ %s' % (a_, b_), 9: b_, 0xa: '%s | %s' % (a_, b_), 0xb: '%s & %s' % (a_, b_), 0xc: '%s & %s' % (a_, b_)}[op0]
            if op0 == 9: rsy = bsy
            if lv or op0 == 0xc:
                s.L('qr = %s;' % e); s.flags(lv, 'nz'); s.fsrc = 'nz'; res = 'qr'
                if op0 == 0xc: return
            else: res = e
        if to_mem: s.abs_wr(n.e0, res if res.isalnum() else '(uint16_t)(%s)' % res)
        else: s.put(opa, res, rsy)
        if lv == 0 and op0 != 9: pass
    def try_pair(s, n):
        """add + add with carry (or sub + sub with borrow) on two registers: one 32-bit sum. True: both are done"""
        if n.cls != 'plain' or n.op0 not in (0, 2) or n.opa not in (1, 2, 3, 4) or (n.op1 == 4 and n.opn == 3): return False
        b = nxt(n)
        if b not in s.set or b in entries or b in labels: return False
        m_ = P[b]
        if m_.cls != 'plain' or m_.op0 != n.op0 + 1 or m_.opa not in (1, 2, 3, 4) or m_.opa == n.opa: return False
        if after(n) & n.defs & FLAGS != F_C or after(m_) & m_.defs & (F_S | F_C): return False
        def parts(x):
            if x.op1 == 1: return x.opa, '%d' % (x.op & 0x3f), x.op & 0x3f
            if x.op1 == 4 and x.opn == 1: return x.opb, '0x%x' % x.e0, x.e0
            if x.op1 == 4 and x.opn == 0: return x.opa, None, None
            if x.op1 == 0 and s.bo is not None: return x.opa, 'mem', None
            return None
        lo, hi = parts(n), parts(m_)
        if not lo or not hi or lo[0] not in (1, 2, 3, 4) or hi[0] not in (1, 2, 3, 4) or hi[0] == n.opa: return False
        if m_.op1 == 4 and m_.opn == 0 and (m_.opb == n.opa or m_.opb not in (1, 2, 3, 4)): return False
        if n.op1 == 4 and n.opn == 0 and n.opb not in (1, 2, 3, 4): return False
        ls, hs = s.sym.get(lo[0]), s.sym.get(hi[0])
        a_ = 'p%d' % ls[1] if ls and hs and ls[0] == 'lo' and hs == ('hi', ls[1]) else '((r%d << 16) | r%d)' % (hi[0], lo[0])
        sg = '+' if n.op0 == 0 else '-'
        if lo[2] is not None and hi[2] is not None: b_ = '0x%xu' % ((hi[2] << 16) | lo[2])
        else:
            def e(x, p_):
                if p_[2] is not None: return p_[1]
                if x.op1 == 0: return s.rd_at(('B', s.bo + (x.op & 0x3f)), None)
                return 'r%d' % x.opb
            el = e(n, lo); eh = e(m_, hi)
            if 'TR_LD' in el or 'TR_LD' in eh: s.L('qa = %s; qb = %s;' % (el, eh)); el, eh = 'qa', 'qb'; s.fsrc = None
            b_ = '((%s << 16) | %s)' % (eh, el)
        k = s.pair('%s %s %s' % (a_, sg, b_))
        s.put(n.opa, 'p%d & 0xffff' % k, ('lo', k)); s.put(m_.opa, 'p%d >> 16' % k, ('hi', k))
        lv = after(m_) & m_.defs & FLAGS
        if lv: s.L('qr = r%d;' % m_.opa); s.flags(lv, 'nz'); s.fsrc = 'nz'
        else: s.fsrc = None
        s.pend += n.cost + m_.cost; s.pcount += 2
        return True
    def special(s, n):
        op = n.op; a, b = n.opa, n.opb
        if n.op0 == 0xf:
            if n.cls == 'nop': return
            if n.cls == 'exp': s.put(2, '(uint32_t)(__builtin_clrsb((int32_t)(int16_t)r4) - 16)'); return
            if n.cls == 'getfr': s.put(b, 'tr_get_fr(c)'); return
            if n.cls == 'divq': s.L('c->r[U_R2] = r2; c->r[U_R3] = r3; c->r[U_R4] = r4; tr_divq(c); r3 = c->r[U_R3];'); s.sym.pop(3, None); return
            if (op & 0xffc0) == 0xfe00: s.L('ds = %d;' % (op & 0x3f)); s.dsym = ('k', op & 0x3f); return
            if (op & 0xf1f8) == 0xf020: s.put(b, 'ds & 0x3f'); return
            if (op & 0xf1f8) == 0xf028: y = s.sym.get(b); s.L('ds = r%d;' % b); s.dsym = y if y and y[0] in ('hi', 'k') else None; return
        if (op & 0xf1f8) in (0xe008, 0xf008, 0xf108):                                               # r4:r3 = rd * rs
            t = lambda sg, r: '(int32_t)(int16_t)r%d' % r if sg else '(int32_t)r%d' % r
            sa, sb_ = (op >> 8) & 1, (op >> 12) & 1
            k = s.pair('(uint32_t)(%s) * (uint32_t)(%s)' % (t(sa, a), t(sb_, b)))
            s.put(4, 'p%d >> 16' % k, ('hi', k)); s.put(3, 'p%d & 0xffff' % k, ('lo', k)); return
        if n.cls == 'shift':
            sh = (op >> 4) & 7; s.L('v = r%d & 31;' % b)
            if sh == 0: s.put(a, '((uint32_t)((int32_t)(int16_t)r%d >> v)) & 0xffff' % a)
            elif sh == 2: s.put(a, '(r%d << v) & 0xffff' % a)
            elif sh == 4: s.put(a, 'r%d >> v' % a)
            elif sh in (1, 5):
                s.L('v = %s;' % ('(uint32_t)((int32_t)(r%d << 16) >> v)' % a if sh == 1 else '(r%d << 16) >> v' % a))
                s.put(3, '(r3 | v) & 0xffff'); s.put(4, 'v >> 16')
            else:
                s.L('v = r%d << v;' % a); s.put(3, 'v & 0xffff'); s.put(4, '(r4 | (v >> 16)) & 0xffff')
            return
        bitop = (op >> 4) & 3; lv = after(n) & F_Z                                                  # test / set / clear / flip a bit
        if n.cls == 'bit':
            off = 'v'
            if (op & 0xf1c0) == 0xe040: off = '%d' % (op & 15)
            else: s.L('v = r%d & 15;' % b)
            if lv: s.L('qr = r%d & (1u << %s); fZ = qr == 0;' % (a, off)); s.fsrc = 'z'
            if bitop: s.put(a, {1: 'r%d | (1u << %s)', 2: 'r%d & ~(1u << %s)', 3: 'r%d ^ (1u << %s)'}[bitop] % (a, off))
            return
        off = op & 15; far = (op & 0xf1c0) == 0xe1c0
        e = s.far(a) if far else s.val(a); sy = None if far else s.symof(a)
        s.L('v = %s;' % s.rd_at(sy, e))
        if lv: s.L('qr = v & (1u << %d); fZ = qr == 0;' % off); s.fsrc = 'z'
        if bitop: s.wr_at(sy, e, {1: 'v | (1u << %d)', 2: 'v & ~(1u << %d) & 0xffff', 3: 'v ^ (1u << %d)'}[bitop] % off)
    # -- the function
    def emit(s):
        s.pend = s.pcount = 0; s.fresh(); prev_falls = None
        order = s.nodes; skip = None
        for i, a in enumerate(order):
            if a == skip: skip = None; continue
            n = P[a]
            joined = prev_falls == a
            if a in entries or a in labels or not joined:
                if joined: s.charge(); s.home()
                s.pend = s.pcount = 0
                s.out.append('%s:' % lbl(a)); s.fresh(); s.so, s.bo = state[a]; s.hbo = s.bo
            assert (s.so, s.bo) == state[a] or (state[a][0] == s.so and state[a][1] is None), (hex(a), s.so, s.bo, state[a])
            if state[a][1] is None and s.bo is not None: s.home(); s.bo = None
            prev_falls = nxt(n)
            if n.cls == 'plain' and s.try_pair(n): skip = nxt(n); prev_falls = nxt(P[skip]); s.fall(skip, i + 1); continue
            s.pend += n.cost; s.pcount += 1
            if n.cls in ('plain', 'nop', 'divq', 'bit', 'bitm', 'shift', 'exp', 'getfr'):
                if n.op0 < 0xe: s.rem(n)
                else: s.special(n)
                s.fall(a, i)
            elif n.cls == 'push':
                for k in range(n.opn):
                    r = n.opa - k
                    s.L('TR_ST(%s, %s);' % (s.pt(s.so - k), s.val(r)))
                s.so -= n.opn; s.fall(a, i)
            elif n.cls == 'pop':
                for k in range(n.opn):
                    r = n.opa + 1 + k
                    if r == 5: s.L('c->r[U_BP] = TR_LD(%s);' % s.pt(s.so + 1 + k)); s.bo = s.hbo = None
                    else: s.put(r, 'TR_LD(%s)' % s.pt(s.so + 1 + k))
                s.so += n.opn; s.fall(a, i)
            elif a in switches:
                s.L('v = TR_LD(%s); x = ((v & 0x3f) << 16) | TR_LD(%s);' % (s.pt(s.so + 1), s.pt(s.so + 2))); s.so += 2; s.home(); s.charge()
                s.L('ds = v >> 10; fN = (v >> 9) & 1; fZ = (v >> 8) & 1; fS = (v >> 7) & 1; fC = (v >> 6) & 1;')
                ts = [t for t in to_switch[a] if t in s.set and state[t] == (s.so, s.bo)]
                if ts: s.L('switch (x) { %s }' % ' '.join('case 0x%x: goto %s;' % (t, lbl(t)) for t in ts)); labels.update(ts)
                s.L('c->r[1] = r1; c->r[2] = r2; c->r[3] = r3; c->r[4] = r4; TR_LIVE(0x3ff); return tr_goto(c, x, %s, left, v);' % s.pt(s.so)); prev_falls = None
            elif n.cls in ('gotomr', 'callmr'):
                s.home(); s.charge(); s.L('v = ((ds & 0x3f) << 10) | (fN << 9) | (fZ << 8) | (fS << 7) | (fC << 6);')
                if n.cls == 'callmr':
                    back = nxt(n); keep = live.get(back, ALL); s.L('TR_ST(%s, 0x%x); TR_STSR(%s, v | 0x%x, 0x%x);' % (s.pt(s.so), back & 0xffff, s.pt(s.so - 1), a >> 16, keep & (FLAGS | DS)))
                s.L('c->r[1] = r1; c->r[2] = r2; c->r[3] = r3; c->r[4] = r4; TR_LIVE(0x3ff); return tr_goto(c, ((r4 & 0x3f) << 16) | r3, %s, left, v);' % s.pt(s.so - (2 if n.cls == 'callmr' else 0)))
                if n.cls == 'gotomr': prev_falls = None
                else: s.fresh(); s.fall(a, i)
            elif n.cls == 'reti':
                s.home(); s.charge(); s.L('c->r[1] = r1; c->r[2] = r2; c->r[3] = r3; c->r[4] = r4; TR_LIVE(0x3ff); return tr_reti(c, %s, left);' % s.pt(s.so)); prev_falls = None
            elif n.cls == 'setfr':                                                                  # the interrupt switches, with everything else that is in fr
                s.pend -= n.cost; s.pcount -= 1; s.home(); s.L('if (((r%d >> 13) ^ c->bnk) & 1) { %s }' % (n.opb, s.exit(a, s.so, ALL, FLAGS)))      # (the other register bank: the interpreter's)
                s.pend += n.cost; s.pcount += 1; lv = after(n); s.L('tr_set_fr(c, r%d); if (c->sirq) { %s }' % (n.opb, s.exit(nxt(n), s.so, lv, lv & FLAGS)))
                s.fall(a, i)
            elif n.cls == 'ret':
                k = 0
                for r in range(n.opa + 1, 6):
                    if r == 5: s.L('c->r[U_BP] = TR_LD(%s);' % s.pt(s.so + 1 + k)); s.bo = s.hbo = None
                    else: s.put(r, 'TR_LD(%s)' % s.pt(s.so + 1 + k))
                    k += 1
                s.home(); s.charge(); lv = after(n)
                for r in (1, 2, 3, 4):
                    if lv & RB(r): s.L('c->r[%d] = r%d;' % (r, r))
                s.L('TR_LIVE(0x%x); TR_RET(%s);' % (lv | FLAGS | DS, s.pt(s.so + 1 + k)))
                prev_falls = None
            elif n.cls == 'irqop':
                low = n.op & 0x7f
                s.L({0x48: 'c->enable_irq = 0;', 0x49: 'c->enable_irq = 1;', 0x40: 'c->enable_irq = 0; c->enable_fiq = 0;', 0x41: 'c->enable_irq = 1; c->enable_fiq = 0;', 0x4d: 'c->ine = 0;', 0x4f: 'c->ine = 1;'}[low])
                lv = after(n); s.home(); s.L('if (c->sirq) { %s }' % s.exit(nxt(n), s.so, lv, lv & FLAGS))
                s.fall(a, i)
            elif n.cls in ('jcc', 'jmp'):
                t = n.target; inT = t in s.set; back = inT and t <= a
                s.home()
                if n.cls == 'jcc':
                    c_ = COND_CMP.get(n.cond) if s.fsrc == 'cmp' else COND_NZ.get(n.cond) if s.fsrc == 'nz' or (s.fsrc == 'z' and n.cond in (4, 5)) else None
                    c_ = c_ or COND_V[n.cond]
                    if inT:
                        s.charge()
                        if back: s.L('if (%s) { if (left <= 0) { %s } goto %s; }' % (c_, s.exit(t, s.so, live.get(t, ALL), live.get(t, ALL) & FLAGS), lbl(t)))
                        else: s.L('if (%s) goto %s;' % (c_, lbl(t)))
                    else: s.L('if (%s) { %s }' % (c_, s.exit(t, s.so, live.get(t, ALL), live.get(t, ALL) & FLAGS)))
                    s.fall(a, i)
                else: s.jump(t, inT, back); prev_falls = None
            elif n.cls == 'goto':
                t = n.target; inT = t in s.set; s.home(); s.jump(t, inT, inT and t <= a); prev_falls = None
            elif n.cls == 'call': s.call(n); s.fall(a, i, True)
            else: raise AssertionError((hex(a), n.cls))
        return s.finish()
    def jump(s, t, inT, back):
        lv = live.get(t, ALL)
        if inT:
            s.charge()
            if back: s.L('if (left <= 0) { %s }' % s.exit(t, s.so, lv, lv & FLAGS))
            s.L('goto %s;' % lbl(t))
        else: s.L('{ %s }' % s.exit(t, s.so, lv, lv & FLAGS))
    def fall(s, a, i, called=False):
        """into the next instruction, which may not be ours or may not be the next in line"""
        t = nxt(P[a])
        if t in s.set:
            j = i + 1
            if j < len(s.nodes) and s.nodes[j] == t: return
            s.home(); s.charge(); s.L('goto %s;' % lbl(t)); labels.add(t); return
        s.home(); lv = live.get(t, ALL); s.L('{ %s }' % s.exit(t, s.so, lv, lv & FLAGS))
    def call(s, n):
        t, back = n.target, nxt(n); s.home(); s.charge(); so = s.so
        keep = live.get(back, ALL)
        sr = '0x%x' % (n.a >> 16)
        if keep & DS: sr = '((ds & 0x3f) << 10) | ' + sr
        if keep & FLAGS: sr += ' | ' + s.flagword(keep & FLAGS)
        s.L('TR_ST(%s, 0x%x); TR_STSR(%s, %s, 0x%x);' % (s.pt(so), back & 0xffff, s.pt(so - 1), sr, keep & (FLAGS | DS)))
        need = live[t] if t in live else ALL
        direct = t in T and t in entries and not args.only
        if direct or t in HOST_FN:
            for r in (1, 2, 3, 4):
                if need & RB(r): s.L('c->r[%d] = r%d;' % (r, r))
            if need & (DS | FLAGS): s.L('c->r[U_SR] = ((ds & 0x3f) << 10) | %s;' % s.flagword(need & FLAGS))
            if direct: s.L('x = TR_CALL(%d, tf_%d(c, %d, %s, left));' % (comp_of[t], comp_of[t], ei_of[t], s.pt(so - 2)))
            else: s.L('TR_LIVE(0x%x); x = tr_host(c, 0x%x, %s, left);' % (need, t, s.pt(so - 2)))
            s.L('if (x != 0x%x) return x;' % back)
            if back in s.set:
                s.L('left = c->left;'); s.fresh()
                for r in (1, 2, 3, 4):
                    if keep & RB(r): s.L('r%d = c->r[%d];' % (r, r))
            else: s.L('return x;'); s.out.append('/*out*/')
        else:
            s.L('{ %s }' % s.exit(t, so - 2, need | (keep & 0), need & FLAGS))
        s.fresh()
    def finish(s):
        ci = s.ci; body = s.out; H = []
        L = []
        ent = s.ents[:]; e0 = ent[0]
        inl = 0
        for a in ent: inl |= live[a]
        def loads(mask):
            r = ['r%d = c->r[%d];' % (k, k) for k in (1, 2, 3, 4) if mask & RB(k)]
            if mask & DS: r.append('ds = c->r[U_SR] >> 10;')
            for m_, v, b_ in ((F_N, 'fN', 9), (F_Z, 'fZ', 8), (F_S, 'fS', 7), (F_C, 'fC', 6)):
                if mask & m_: r.append('%s = (c->r[U_SR] >> %d) & 1;' % (v, b_))
            return ' '.join(r)
        L.append(('TR_HOT' if s.nodes[0] in HOT else 'TR_COLD') + ' uint32_t tf_%d(UnspCore *c, unsigned ei, uint16_t *sp, int left)' % ci); L.append('{')
        L.append('    uint32_t r1 TR_0, r2 TR_0, r3 TR_0, r4 TR_0, ds TR_0, fN TR_0, fZ TR_0, fS TR_0, fC TR_0, v TR_0, qa, qb, qr, x%s; uint16_t *b;' % ''.join(', p%d' % k for k in range(s.maxp)))
        if len(ent) > 1:
            L.append('    static const TrEntry te[] TR_TAB = { %s };' % ', '.join('{ &&%s, %d, %d }' % (lbl(a), state[a][0] - s.low, NOBP if state[a][1] is None else state[a][1] - state[a][0]) for a in ent))
            L.append('    if (ei) { b = tr_mid(c, &te[ei], sp); if (!b) return 0; %s goto *te[ei].at; }' % loads(inl))
        so, bo = state[e0]
        L.append('    b = sp - %d;%s %s goto %s;' % (so - s.low, '' if bo is None else ' if ((c->r[U_BP] & 0xffff) != TR_VAL(sp + %d)) return 0;' % (bo - so), loads(live[e0]), lbl(e0)))
        # calls whose code after the return is not ours: the call is the end
        txt = []
        skip = False
        for t in body:
            if t == '/*out*/': skip = True; continue
            if skip:
                if t.endswith(':'): skip = False
                else: continue
            txt.append(t)
        L += txt
        if s.exits:
            L.append('    static const TrExit tx[] = { %s };' % ', '.join('{ 0x%04x, 0x%02x, %d, %d, %d }' % (t & 0xffff, t >> 16, 1 if fl else 0, so_ - s.low, pend) for t, so_, pend, fl, lm in s.exits))
            sv = ' '.join('c->r[%d] = r%d;' % (k, k) for k in (1, 2, 3, 4) if s.exit_live & RB(k))
            L.append('XEXIT: %s return tr_exit(c, &tx[x], b, left, %s, %s);' % (sv, 'ds' if s.exit_live & DS else '0', 'v' if s.exit_live & FLAGS else '0'))
        L.append('}')
        return '\n'.join(L)

srcs = []; nex = 0
rng = range(len(comps))
if args.only: x, y = (int(v) for v in args.only.split('..')); rng = range(x, min(y + 1, len(comps)))
for ci in rng:
    f = Fn(ci); srcs.append((len(comps[ci]), ci, f));
# (labels found while emitting — a stretch that goes on somewhere else — must be known before the others are written: two rounds)
for _ in range(3):
    n0 = len(labels)
    for _n, ci, f in srcs: g = Fn(ci); g.emit()
    if len(labels) == n0: break
texts = []
for k_, ci, f in srcs: g = Fn(ci); texts.append((k_, g.emit())); nex += len(g.exits)

# ---- files
ent_list = sorted(a for a in entries if comp_of[a] in rng and ei_of.get(a, 999) < 256)
HB = 1
while (1 << HB) < len(ent_list) * 2: HB += 1
HSZ = 1 << HB; hk = [0xffffffff] * HSZ; hv = [0] * HSZ
for a in ent_list:
    h = ((a * 2654435761) & 0xffffffff) >> (32 - HB)
    while hk[h] != 0xffffffff: h = (h + 1) & (HSZ - 1)
    hk[h] = a; hv[h] = (comp_of[a] << 16) | ei_of[a]
nf = len(comps)
out = ['/* generated by tools/smart/tr_gen.py: %d instructions in %d functions, %d entry points */' % (sum(len(comps[c]) for c in rng), len(rng), len(ent_list)), '#include "smart_tr_head.h"']
out.append('static const TrFn tr_fns[%d] TR_TAB = { %s };' % (nf, ', '.join('tf_%d' % i if i in rng else '0' for i in range(nf))))
out.append('#define TR_HBITS %d\n#define TR_HSZ %d' % (HB, HSZ))
out.append('static const uint32_t tr_hkey[TR_HSZ] = {\n%s };' % ',\n'.join(', '.join('0x%x' % x for x in hk[i:i + 12]) for i in range(0, HSZ, 12)))
out.append('static const uint32_t tr_hval[TR_HSZ] = {\n%s };' % ',\n'.join(', '.join('0x%x' % x for x in hv[i:i + 12]) for i in range(0, HSZ, 12)))
out.append('#define TR_NENTRIES %d' % len(ent_list)); out.append('#define TR_MAXADDR 0x%x' % ((max(ent_list) | 7) + 9))
sample = sorted(T)[::max(1, len(T) // 61)][:61]
out.append('static const uint32_t tr_chk_addr[%d] = { %s };' % (len(sample), ', '.join('0x%x' % a for a in sample)))
out.append('static const uint16_t tr_chk_val[%d] = { %s };' % (len(sample), ', '.join('0x%04x' % word(a) for a in sample)))
out.append('#define TR_NCHK %d' % len(sample))
outdir = os.path.dirname(os.path.abspath(args.out))
for f in glob.glob(os.path.join(outdir, 'smart_tr_[0-9]*.c')): os.remove(f)
open(os.path.join(outdir, 'smart_tr_head.h'), 'w', newline='\n').write('\n'.join('uint32_t tf_%d(UnspCore *c, unsigned ei, uint16_t *sp, int left);' % i for i in rng) + '\n')
chunks = []; cur = []; cn = 0
for k_, t in texts:
    cur.append(t); cn += k_
    if cn >= args.chunk: chunks.append(cur); cur = []; cn = 0
if cur: chunks.append(cur)
for k, ch in enumerate(chunks):
    open(os.path.join(outdir, 'smart_tr_%d.c' % k), 'w', newline='\n').write('/* generated by tools/smart/tr_gen.py */\n#include "smart_tr_chunk.h"\n' + '\n'.join(ch) + '\n')
open(args.out, 'w', newline='\n').write('\n'.join(out) + '\n')
print('%d functions, %d entries, %d exits, %d files;  %.1f s' % (len(rng), len(ent_list), nex, len(chunks), time.time() - T0))
if os.environ.get('TRWHY'):
    h = np.load(os.environ['TRWHY']); r = collections.defaultdict(lambda: [0, 0])
    for a in P:
        c = h[a - BASE] if 0 <= a - BASE < len(h) else 0
        if c <= 0: continue
        why = 'translated' if a in T else (P[a].why if not P[a].ok else "the host's" if a in HOOKS else 'stack' if state.get(a, BAD) == BAD else 'form' if not takes(a) else 'too rare')
        r[why][0] += c
    tt = sum(v[0] for v in r.values()); print('interpreted, by reason:', ', '.join('%s %.1f%%' % (k, 100 * v[0] / tt) for k, v in sorted(r.items(), key=lambda x: -x[1][0])))
    L = sorted(((h[a - BASE], a) for a in P if 0 <= a - BASE < len(h) and h[a - BASE] > 0 and a not in T), reverse=True)
    last = None
    for c, a in L[:400]:
        why = P[a].why if not P[a].ok else "the host's" if a in HOOKS else 'stack' if state.get(a, BAD) == BAD else 'form' if not takes(a) else 'too rare'
        if why not in ('too rare', "the host's") and c > L[0][0] / 400: print('%06x %04x %-12s %.2f%% %s %s' % (a, P[a].op, why, 100 * c / tt, P[a].cls, state.get(a)))
if os.environ.get('TRASK'):
    for x in os.environ['TRASK'].split(','):
        a = int(x, 16); n = P[a]; print('%06x op %04x %s ok %s weight %.4f state %s hook %s takes %s in T %s switch %s' % (a, n.op, n.cls, n.ok, weight[a], state.get(a), a in HOOKS, takes(a), a in T, '%x' % switch_of[a] if a in switch_of else None))
