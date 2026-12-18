"""Drives the Uratama core (ura_pc.dll): u = U(rom); u.secs(4); u.tap(1); u.shot('a.png')."""
import ctypes, os
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
class U:
    def __init__(s, rom_path, eeprom=None):
        s.d = ctypes.CDLL(os.path.join(HERE, 'ura_pc.dll'))
        s.d.u_cycles.restype = s.d.u_instr.restype = ctypes.c_uint64; s.d.u_tone.restype = ctypes.c_uint32
        s.d.u_peek.restype = ctypes.c_uint8
        r = open(rom_path, 'rb').read(); s.d.u_init(r, len(r))
        if eeprom: s.d.u_eeprom(ctypes.create_string_buffer(bytes(eeprom), 2048), 1)
    def secs(s, t):
        n = int(t * 1000000)
        while n > 0:
            k = min(n, 20000); s.d.u_run(k); n -= k
            c = s.d.u_crashed()
            if c >= 0: raise RuntimeError('crashed: op %02x at %04x' % (c >> 16, c & 0xFFFF))
    def tap(s, k, hold=0.15, gap=0.6): s.d.u_keys(k); s.secs(hold); s.d.u_keys(0); s.secs(gap)
    def picture(s):
        b = ctypes.create_string_buffer(32 * 30); s.d.u_picture(b)
        im = Image.new('L', (32, 30), 225)
        for i, v in enumerate(b.raw):
            if v: im.putpixel((i % 32, i // 32), 25)
        return im
    def icons(s):
        b = ctypes.create_string_buffer(10); s.d.u_icons(b); return list(b.raw)
    def eeprom(s):
        b = ctypes.create_string_buffer(2048); s.d.u_eeprom(b, 0); return b.raw
    def peek(s, a): return s.d.u_peek(a)
