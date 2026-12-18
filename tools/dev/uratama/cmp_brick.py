"""Lockstep check of ura_core against BrickEmuPy's SPLB32 core, interrupts timed by BrickEmuPy.
   python cmp_brick.py <brickemupy dir> <rom> [max instructions] [key script: instr:mask,instr:mask,...]"""
import sys, ctypes, os
BR, ROM = sys.argv[1], sys.argv[2]
MAX = int(sys.argv[3]) if len(sys.argv) > 3 else 5_000_000
KEYS = {int(a): int(b) for a, b in (p.split(':') for p in sys.argv[4].split(','))} if len(sys.argv) > 4 else {}
sys.path.insert(0, BR)
from cores.SPLB32 import SPLB32
import importlib; ht = importlib.import_module("peripherals.HT24LC08")
ht.ROM_SIZE = 2048; ht.HW_ADDR_MASK = 0xF0          # the Uratama's 24C16
from interconnect import Interconnect
class Emu:
    def audio_handler(self, *a): pass
    def svg_element_handler(self, *a): pass
    def serial_tx_handler(self, *a): pass
ic = Interconnect(Emu())
b = SPLB32({'rom_path': ROM, 'port_pullup': {'PC': 8}}, 4000000, ic)
ht.HT24LC08({'port': 'PC', 'SDA': 8, 'SCL': 4, 'hw_address': 160}, ic)
b._SP = 0xFF
d = ctypes.CDLL(os.path.abspath('ura_cmp.dll'))
data = open(ROM, 'rb').read(); d.c_init(data, len(data))
r = (ctypes.c_uint32 * 8)()
def mine(): d.c_regs(r); return list(r)
def press(mask):
    for i, bit in enumerate((1, 2, 4)):
        ic.emit_pin(None, 'PA', bit, 1 if mask & bit else -1)
    d.c_keys(mask)
mb = (ctypes.c_uint8 * 0x700)()
def memdiff():
    d.c_mem(mb); out = []
    for a in range(0x40, 0x500):
        if mb[a] != b._RAM[a - 0x40]: out.append('%03X mine %02X brick %02X' % (a, mb[a], b._RAM[a - 0x40]))
    for a in range(0x200):
        if mb[0x500 + a] != b._DPRAM[a]: out.append('LCD %03X mine %02X brick %02X' % (a, mb[0x500 + a], b._DPRAM[a]))
    return out
last = []; n = 0
while n < MAX:
    if n in KEYS: press(KEYS[n])
    pc_before = b._PC
    b.clock()
    if b._CPU_ENBL:
        d.c_step()
        if b._PC == b._addr_irq and mine()[0] != b._addr_irq: d.c_irq()
    else:
        d.c_step()                       # the write to $04 that halts
        while not b._CPU_ENBL: b.clock()
        d.c_wake()
    d.c_setirq(b._IREQ, b._WAKEUPREQ)   # the pending flags as BrickEmuPy has them (it decides the timing)
    n += 1
    t = [b._PC, b._A, b._X, b._Y, b._SP, b._get_ps()]; m = mine()
    bad = t[:5] != m[:5] or (t[5] & 0xCF) != (m[5] & 0xCF) or d.c_crashed()
    if not bad and n % 20000 == 0: bad = bool(memdiff())
    if bad:
        print('DIFF after instruction', n)
        for x in last[-14:]: print('   ', x)
        print('  brick %04X A=%02X X=%02X Y=%02X S=%02X P=%02X' % tuple(t))
        print('  mine  %04X A=%02X X=%02X Y=%02X S=%02X P=%02X halted=%d' % tuple(m[:7]))
        for x in memdiff()[:20]: print('   ', x)
        break
    last.append('%6d %04X A=%02X X=%02X Y=%02X S=%02X P=%02X' % (n, *t)); last = last[-14:]
else:
    print('no difference in', n, 'instructions; memory differences:', memdiff()[:10])
# the last screen of both, side by side (cmp_last.png): to see the run went where the keys meant it to
import json
from PIL import Image
S = os.path.dirname(os.path.abspath(__file__))
dots = json.load(open(os.environ.get('URA_DOTMAP', 'dotmap.json')))   # "byte_bit": [x, y]
def pic(lcd):
    im = Image.new('L', (32, 30), 255)
    for k, (x, y) in dots.items():
        by, bi = map(int, k.split('_'))
        if lcd[by] >> bi & 1: im.putpixel((x, y), 0)
    return im.resize((128, 120), Image.NEAREST)
d.c_mem(mb)
W = Image.new('L', (264, 120), 255); W.paste(pic(list(mb[0x500:])), (0, 0)); W.paste(pic(b._DPRAM), (136, 0)); W.save('cmp_last.png')
