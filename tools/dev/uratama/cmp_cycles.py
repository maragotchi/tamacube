"""Where the two cores' cycle counts start to differ: per opcode. python cmp_cycles.py <brickemupy> <rom> [instructions]"""
import sys, ctypes, os, collections
BR, ROM = sys.argv[1], sys.argv[2]; MAX = int(sys.argv[3]) if len(sys.argv) > 3 else 11000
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
d = ctypes.CDLL(os.path.abspath('ura_cmp.dll')); data = open(ROM, 'rb').read(); d.c_init(data, len(data))
d.c_cycles.restype = ctypes.c_uint64
bad = collections.Counter(); seen = {}
for n in range(MAX):
    pc = b._PC; op = b._read_mem(pc)
    c0 = d.c_cycles()
    e = b.clock() / 4
    if not b._CPU_ENBL: break
    d.c_step()
    if b._PC == b._addr_irq: d.c_irq_free()
    dm = d.c_cycles() - c0
    d.c_setirq(b._IREQ, b._WAKEUPREQ)
    if dm != e:
        bad[(op, e, dm)] += 1; seen.setdefault((op, e, dm), pc)
for (op, e, dm), k in bad.most_common(): print('op %02X at %04X: brick %.0f mine %d  (x%d)' % (op, seen[(op, e, dm)], e, dm, k))
print('checked', n)
