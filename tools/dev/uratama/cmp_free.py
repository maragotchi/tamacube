"""Both cores on their own clocks (no syncing): how long they stay together. python cmp_free.py <brickemupy dir> <rom> [max]"""
import sys, ctypes, os
BR, ROM = sys.argv[1], sys.argv[2]; MAX = int(sys.argv[3]) if len(sys.argv) > 3 else 3_000_000
sys.path.insert(0, BR)
from cores.SPLB32 import SPLB32
import importlib; ht = importlib.import_module("peripherals.HT24LC08"); ht.ROM_SIZE = 2048; ht.HW_ADDR_MASK = 0xF0
from interconnect import Interconnect
class Emu:
    def audio_handler(self, *a): pass
    def svg_element_handler(self, *a): pass
    def serial_tx_handler(self, *a): pass
ic = Interconnect(Emu())
b = SPLB32({'rom_path': ROM, 'port_pullup': {'PC': 8}}, 4000000, ic)
ht.HT24LC08({'port': 'PC', 'SDA': 8, 'SCL': 4, 'hw_address': 160}, ic); b._SP = 0xFF
d = ctypes.CDLL(os.path.abspath('ura_pc.dll')); data = open(ROM, 'rb').read(); d.u_init(data, len(data))
r = (ctypes.c_uint32 * 8)()
n = 0; last = []; bm = 0
_clk = b.clock
def _c():
    global bm
    e = _clk(); bm += e; return e
b.clock = _c
while n < MAX:
    while not b._CPU_ENBL: b.clock()
    d.u_regs(r)
    while r[6]: d.u_step(); d.u_regs(r)
    t = [b._PC, b._A, b._X, b._Y, b._SP]
    if t[0] == b._addr_irq and r[0] != b._addr_irq:   # BrickEmuPy entered the interrupt after its instruction; mine does at the start of the next step
        b.clock(); d.u_step(); n += 1; continue
    if t != list(r[:5]):
        print('brick IREQ %02X INT %02X T1K %d TM0 %04X TM1 %04X TCTL %02X TBASE %02X cpu cycles %.1f  div %d' % (b._IREQ, b._INT_CTRL, b._T1KHZ, int(b._TM0), int(b._TM1), b._TIMER_CTRL, b._TIME_BASE, bm / 4, b._CPU_DIV))
        q = (ctypes.c_uint32 * 8)(); d.u_dbg(q)
        print('mine  ireq %02X int %02X t1k %d P %02X next_tick %d tm0 %04X tm1 %04X wake %02X cycles %d' % (*q, r[7]))
        print('apart after', n, 'instructions'); [print('   ', x) for x in last[-8:]]
        print('  brick %04X A=%02X X=%02X Y=%02X S=%02X' % tuple(t)); print('  mine  %04X A=%02X X=%02X Y=%02X S=%02X' % tuple(r[:5])); break
    last.append('%04X' % t[0]); last = last[-8:]
    b.clock(); d.u_step(); n += 1
else: print('together for', n)
