"""The board's own Smart core (firmware/smart/src/core, as it is now) on the PC: run it, press and touch, look at it, listen to it.

python tools/smart/bench/lab.py [OUT.png]    builds it, starts roms/smart.bin and lays out twelve pictures of its first two minutes

From a script:
    from lab import Lab, sheet, BTN, TL, TR, BL, BR
    toy = Lab()                 # a machine of its own, started from the ROM
    toy.step(20)                # seconds of the toy's time
    toy.press(); toy.tap(TL)    # the button; a tap of the top left quarter
    toy.swipe(BR, BL)           # from the right to the left
    toy.picture()               # 128 x 128 x 3
    toy.save('here'); toy.load('here')

`pc_core/` is the older copy of the core and lacks some of what the board has; this one is the board's. The generated translation (smart_tr_*.c)
is used when it is there. Needs zig (pip install ziglang), numpy and Pillow."""
import concurrent.futures, ctypes as C, glob, hashlib, os, shutil, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
CORE = os.path.join(PROJECT, 'firmware', 'smart', 'src', 'core')
OUT = os.path.join(PROJECT, 'build', 'smart_bench')
ROM = os.path.join(PROJECT, 'roms', 'smart.bin')
HZ, RATE = 240e6, 44100            # the clock the core counts in, as on the board; the sound's rate
BR, TR, TL, BL, BTN = 1, 2, 4, 8, 16
NEW, TAP = 0x20, 0x40              # smart_touch.h: what the app knows of a finger and the game does not


def _run(command):
    for _ in range(3):             # (zig fails now and then when several of them share its cache for the first time)
        r = subprocess.run(command, capture_output=True, text=True)
        if r.returncode == 0:
            return
    raise SystemExit(r.stderr[:5000])


def build():
    """The library's path. Each piece of the translation is compiled once and kept, by its contents."""
    zig = [sys.executable, '-m', 'ziglang', 'cc', '-O2', '-target', 'x86_64-windows-gnu', '-w', '-DSM_RAMSPLIT', '-I' + CORE]
    os.makedirs(OUT, exist_ok=True)
    pieces = sorted(glob.glob(os.path.join(CORE, 'smart_tr_[0-9]*.c')))
    heads = b''.join(open(f, 'rb').read() for f in sorted(glob.glob(os.path.join(CORE, '*.h'))) if os.path.basename(f) not in ('smart_lib.h', 'smart_if.h'))
    objects, jobs = [], []
    for f in pieces:
        o = os.path.join(OUT, '%s_%s.o' % (os.path.basename(f)[:-2], hashlib.md5(heads + open(f, 'rb').read()).hexdigest()[:16]))
        objects.append(o)
        if not os.path.exists(o):
            jobs.append(zig + ['-c', '-o', o, f])
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        list(pool.map(_run, jobs))
    dll = os.path.join(OUT, 'smart_board.dll')
    _run(zig + ['-shared', *([] if pieces else ['-DNO_TR']), '-o', dll, os.path.join(HERE, 'boardcore.c'), *objects])
    return dll


class Lab:
    def __init__(self, dll=None, rom=ROM):
        copy = os.path.join(tempfile.mkdtemp(prefix='smlab'), 'smart.dll')   # every machine has a library of its own: the core is one per library
        shutil.copy(dll or build(), copy)
        self.d = d = C.CDLL(copy)
        d.bench_load.argtypes = d.bench_save.argtypes = [C.c_char_p]
        d.sm_boot.argtypes = d.sm_set_audio_rate.argtypes = d.sm_chip_set_counter.argtypes = d.sm_set_frame_hz.argtypes = [C.c_double]
        d.sm_run.argtypes = [C.c_uint64]
        d.sm_input.argtypes = [C.c_uint]
        d.sm_touch_play.argtypes = [C.c_char_p, C.c_int]
        d.sm_cycles.restype = d.sm_frame_cycles.restype = C.c_uint64
        d.sm_chip_counter.restype = C.c_double
        d.sm_audio_pop.argtypes = [C.c_void_p, C.c_int]
        d.sm_picture565.argtypes = d.sm_state_save.argtypes = d.sm_chip_regs.argtypes = d.sm_chip_set_regs.argtypes = [C.c_void_p]
        d.sm_state_size.restype = C.c_size_t
        d.sm_state_load.argtypes = [C.c_void_p, C.c_size_t]
        self.fingers = 0           # what is touched now: a sum of quarters
        self.sound = []            # blocks of int16, when `listening`
        self.listening = False
        self._block = (C.c_int16 * 65536)()
        self._start(rom)
        self.fast_menus(True)      # as the app starts

    def _start(self, rom):
        if self.d.bench_load(os.fsencode(rom)):
            raise SystemExit('cannot read ' + str(rom))
        self.d.sm_boot(HZ)
        self.d.sm_set_audio_rate(float(RATE))

    now = property(lambda self: self.d.sm_cycles() / HZ)             # seconds since it started
    screen = property(lambda self: self.d.sm_peek(0x494) & 0xffff)   # which of its screens it shows

    def peek(self, address):
        return self.d.sm_peek(address) & 0xffff

    def fast_menus(self, on):
        self.d.sm_set_fast_menus(int(on))

    def step(self, seconds):
        end = self.d.sm_cycles() + int(seconds * HZ)
        while self.d.sm_cycles() < end:
            self.d.sm_input(self.fingers)      # at every pass, as the app does: a press of the button goes the same way
            self.d.sm_run(min(end, self.d.sm_cycles() + int(HZ / 100)))
            while True:
                n = self.d.sm_audio_pop(self._block, 65536)
                if n and self.listening:
                    self.sound.append(np.frombuffer(self._block, np.int16, n).copy())
                if n < 65536:
                    break

    def press(self, wait=1.0):
        self.d.sm_button()
        self.step(wait)

    # As the app gives them to the game (firmware/smart/src/app/input.cpp). Without its word that a touch was a tap the game waits, as on the toy,
    # until a quarter has been held for 12 of its steps: that is hold().
    def tap(self, quarter, held=0.1, wait=1.0):
        self.fingers = quarter
        self.step(held)
        self.fingers = 0
        self.d.sm_touch_play(bytes([quarter | NEW, quarter | TAP, 0]), 3)
        self.step(wait)

    def swipe(self, start, end, wait=1.0):
        self.d.sm_touch_play(bytes([start | NEW, end, end, 0]), 4)
        self.step(wait)

    def hold(self, quarters, seconds, wait=1.0):
        self.fingers = quarters
        self.step(seconds)
        self.fingers = 0
        self.step(wait)

    def picture(self):
        p = (C.c_uint16 * (128 * 128))()
        self.d.sm_picture565(p)
        a = np.frombuffer(p, np.uint16).reshape(128, 128).astype(np.uint32)
        return np.stack([(a >> 11) * 255 // 31, (a >> 5 & 63) * 255 // 63, (a & 31) * 255 // 31], -1).astype(np.uint8)

    def save(self, name):
        """The whole machine, in two files: the flash image, and the rest with the clock chip."""
        state, regs = (C.c_uint8 * self.d.sm_state_size())(), (C.c_uint16 * 256)()
        self.d.sm_state_save(state)
        self.d.sm_chip_regs(regs)
        path = os.path.join(OUT, name)
        np.savez(path + '.npz', state=np.frombuffer(state, np.uint8), counter=self.d.sm_chip_counter(), regs=np.frombuffer(regs, np.uint16))
        self.d.bench_save(os.fsencode(path + '.flash'))

    def load(self, name):
        path = os.path.join(OUT, name)
        kept = np.load(path + '.npz')
        self._start(path + '.flash')
        state = kept['state'].tobytes()
        if self.d.sm_state_load(state, len(state)):
            raise SystemExit(name + ': saved by another version of the core')
        self.d.sm_chip_set_counter(float(kept['counter']))
        self.d.sm_chip_set_regs(kept['regs'].tobytes())
        self.d.sm_set_audio_rate(float(RATE))


def sheet(pictures, out, columns=6):
    """[(text, picture)] side by side."""
    cell = 128 + 4, 128 + 16
    s = Image.new('RGB', (columns * cell[0], -(-len(pictures) // columns) * cell[1]), 'white')
    for i, (text, p) in enumerate(pictures):
        x, y = i % columns * cell[0], i // columns * cell[1]
        s.paste(Image.fromarray(p), (x, y))
        ImageDraw.Draw(s).text((x + 2, y + 130), str(text), fill='black')
    s.save(out)


if __name__ == '__main__':
    toy = Lab()
    pictures = []
    for _ in range(12):
        toy.step(10)
        pictures.append(('%d s, screen %04x' % (toy.now, toy.screen), toy.picture()))
    where = sys.argv[1] if len(sys.argv) > 1 else os.path.join(OUT, 'first.png')
    sheet(pictures, where)
    print(where)
