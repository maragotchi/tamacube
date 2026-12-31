"""The board's reading of a USB camera's description (firmware/pix/src/app/usbcam_desc.h), run on the PC.

python tools/pix/t_usbcam.py [FOLDER]    FOLDER: the .hpp files of Espressif's usb_host_uvc host tests (host_test/main/parsing/
descriptors, github.com/espressif/esp-usb), which hold the descriptors of real cameras; without it only the ones made here.
Every description is also cut short at every byte, and has bytes changed at random: no answer may read outside it.
Needs zig (pip install ziglang)."""
import ctypes as ct, os, random, re, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__)); APP = os.path.join(HERE, '..', '..', 'firmware', 'pix', 'src', 'app')
CODE = '''#include "usbcam_desc.h"
extern "C" __declspec(dllexport) int look(const uint8_t *d, size_t n, int *o) {
  UsbCameraDesc c; const bool ok = usbCamParse(d, n, &c);
  const int v[] = {c.camera, c.streamInterface, c.format, c.formatIndex, c.frameIndex, c.width, c.height, c.sizes, c.packet, c.endpoint, c.bulk};
  for (int i = 0; i < 11; i++) o[i] = v[i];
  return ok;
}
'''
NAMES = 'camera interface format formatIndex frameIndex width height sizes packet endpoint bulk'.split(); FORMATS = ('none', 'YUY2', 'MJPEG', 'other')


def build():
    d = tempfile.mkdtemp(); src = os.path.join(d, 't.cpp'); dll = os.path.join(d, 't_usbcam.dll'); open(src, 'w').write(CODE)
    subprocess.run([sys.executable, '-m', 'ziglang', 'c++', '-O1', '-std=c++17', '-Wall', '-Wextra', '-shared', '-fno-exceptions', '-fno-rtti', '-nostdlib++',
                    '-target', 'x86_64-windows-gnu', '-I', APP, '-o', dll, src], check=True)
    return ct.CDLL(dll)


kernel = ct.WinDLL('kernel32', use_last_error=True)
kernel.VirtualAlloc.restype = ct.c_void_p; kernel.VirtualAlloc.argtypes = [ct.c_void_p, ct.c_size_t, ct.c_ulong, ct.c_ulong]
kernel.VirtualProtect.argtypes = [ct.c_void_p, ct.c_size_t, ct.c_ulong, ct.POINTER(ct.c_ulong)]
PAGE = 4096; ROOM = 4
fence = kernel.VirtualAlloc(None, (ROOM + 1) * PAGE, 0x3000, 0x04); old = ct.c_ulong()
assert fence and kernel.VirtualProtect(fence + ROOM * PAGE, PAGE, 0x01, ct.byref(old))   # a page behind it that nobody may read


def look(dll, b):
    """The description lies right before a page that cannot be read: one byte too many stops the test."""
    at = fence + ROOM * PAGE - len(b); ct.memmove(at, bytes(b), len(b)); o = (ct.c_int * 11)()
    ok = dll.look(ct.c_void_p(at), ct.c_size_t(len(b)), o)
    return ok, dict(zip(NAMES, o))


def config(*parts):
    body = b''.join(parts); return bytes([9, 2]) + (9 + len(body)).to_bytes(2, 'little') + bytes([1, 1, 0, 0x80, 250]) + body


def interface(number, cls, sub, setting=0, ends=0): return bytes([9, 4, number, setting, ends, cls, sub, 0, 0])


def raw(index, name=b'YUY2'): return bytes([27, 0x24, 4, index, 1]) + name + bytes.fromhex('0000100080000 0aa00389b71'.replace(' ', '')) + bytes([16, 1, 0, 0, 0, 0])


def jpeg(index): return bytes([11, 0x24, 6, index, 1, 0, 1, 0, 0, 0, 0])


def size(kind, index, w, h): return bytes([30, 0x24, kind, index, 0]) + w.to_bytes(2, 'little') + h.to_bytes(2, 'little') + bytes(12) + bytes([0x15, 0x16, 5, 0, 1, 0x15, 0x16, 5, 0])


def endpoint(address, kind, packet): return bytes([7, 5, address, kind]) + packet.to_bytes(2, 'little') + bytes([1])


def samples(folder):
    out = {}
    for f in sorted(os.listdir(folder)):
        if not f.endswith('.hpp'): continue
        text = re.sub(r'/\*.*?\*/', '', open(os.path.join(folder, f), encoding='utf-8', errors='replace').read(), flags=re.S); text = re.sub(r'//[^\n]*', '', text)
        for name, body in re.findall(r'const uint8_t (\w+)\[\]\s*=\s*\{(.*?)\}', text, re.S):
            b = bytes(int(x, 0) for x in re.findall(r'0x[0-9a-fA-F]+|\b\d+\b', body))
            if len(b) > 9 and b[1] == 2: out[f[:-4] + ('' if name == 'cfg_desc' else ' ' + name)] = b
    return out


if __name__ == '__main__':
    dll = build(); bad = 0; C = {}
    V = interface(0, 14, 1); S = interface(1, 14, 2)
    made = {
        'YUY2 320 x 240 before JPEG': (config(V, S, jpeg(1), size(7, 1, 640, 480), size(7, 2, 320, 240), raw(2), size(5, 1, 640, 480), size(5, 2, 320, 240), interface(1, 14, 2, 1, 1), endpoint(0x81, 5, 512)), dict(camera=1, format=1, formatIndex=2, frameIndex=2, width=320, height=240, packet=512, endpoint=0x81)),
        'only JPEG, no 320 x 240: the next larger': (config(V, S, jpeg(1), size(7, 1, 1280, 720), size(7, 2, 640, 480), size(7, 3, 160, 120), interface(1, 14, 2, 1, 1), endpoint(0x82, 5, 1020)), dict(camera=1, format=2, frameIndex=2, width=640, height=480, packet=1020)),
        'only small ones: the largest': (config(V, S, raw(1), size(5, 1, 160, 120), size(5, 2, 176, 144)), dict(camera=1, format=1, frameIndex=2, width=176, height=144)),
        'H.264 only: a camera we cannot read': (config(V, S, raw(1, b'H264'), size(5, 1, 640, 480)), dict(camera=1, format=0, sizes=1)),
        'a keyboard': (config(interface(0, 3, 1, 0, 1), bytes([9, 0x21, 0x11, 1, 0, 1, 0x22, 0x3f, 0]), endpoint(0x81, 3, 8)), dict(camera=0, format=0, packet=0)),
        'a camera with a microphone first': (config(interface(0, 1, 1), interface(1, 1, 2, 1, 1), endpoint(0x84, 5, 200), interface(2, 14, 1), interface(3, 14, 2), jpeg(1), size(7, 1, 320, 240), interface(3, 14, 2, 1, 1), endpoint(0x83, 5, 800)), dict(camera=1, interface=3, format=2, width=320, height=240, packet=800, endpoint=0x83)),
    }
    for name, (b, want) in made.items():
        ok, got = look(dll, b); wrong = [k for k in want if got[k] != want[k]] if ok else ['not read']; bad += bool(wrong); C[name] = b
        print('%-44s %s' % (name, 'ok' if not wrong else 'WRONG %s: %s' % (wrong, got)))
    if len(sys.argv) > 1:
        for name, b in samples(sys.argv[1]).items():
            ok, g = look(dll, b); C[name] = b
            print('%-44s %5d bytes: %s' % (name, len(b), 'refused' if not ok else 'no camera' if not g['camera'] else 'camera, %d sizes, takes %s %d x %d (format %d, picture %d), packets of %d, %s' % (g['sizes'], FORMATS[g['format']], g['width'], g['height'], g['formatIndex'], g['frameIndex'], g['packet'], 'bulk' if g['bulk'] else 'timed')))
    n = 0; rnd = random.Random(1)
    for name, b in C.items():
        for i in range(len(b) + 1): look(dll, b[:i]); n += 1
        for i in range(3000):
            c = bytearray(b); [c.__setitem__(rnd.randrange(len(c)), rnd.randrange(256)) for _ in range(rnd.randint(1, 6))]; look(dll, c); n += 1
    print('%d cut or damaged ones read without leaving their bytes' % n); print('all as wanted' if not bad else '%d wrong' % bad); sys.exit(bad != 0)
