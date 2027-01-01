"""The Pix app's keys and touch on the PC: firmware/pix/src/app/input.cpp and pix.ino's toyButtons(), compiled as they are.

    python t_touch.py            slides across the glass of 30 to 600 ms, both ways, and taps: what the toy's three pads see; then the
                                 shutter: what each key and each place on the glass is in the camera, in the room, and while a photo is saved

A slide counts for the toy (cooking, the arcade's Coffee Cup) when its three pads go down in turn, each for three of its frames at
least, each next one within about 0.2 s and the first one up by the time the third goes down (README, "Cooking").
`Touch` runs the code a millisecond at a time, for tests that feed the buttons to the toy itself.
"""
import ctypes, os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.normpath(HERE + '/../../firmware/pix')

STUBS = {
    'Arduino.h': '''#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
template <typename T> T max(T a, T b) { return a > b ? a : b; }
template <typename T> T min(T a, T b) { return a < b ? a : b; }
#define constrain(v, low, high) ((v) < (low) ? (low) : (v) > (high) ? (high) : (v))
extern "C" uint32_t host_ms;
inline uint32_t millis() { return host_ms; }
struct HostSerial { template <typename... A> void printf(const char *, A...) {} };
extern HostSerial Serial;
''',
    'shake.h': '#pragma once\ninline void shakePoll() {}\n',
    'board_replay.h': '#pragma once\ninline bool boardReplayRecording() { return false; } inline bool boardReplayFinger(bool, int, int, uint32_t) { return false; }\n'
                      'inline bool boardReplayCurving() { return false; } inline void boardReplayNoFinger() {}\n',
    'TamaBoard.h': '''#pragma once
#include <Arduino.h>
#define LCD_WIDTH 480
struct RawKeys { bool a, b, c; };
RawKeys boardReadKeys();
bool boardRotationFlipped();
int touchReadAll(int *xs, int *ys, int max);
void touchWake(); void touchSleep();
''',
    'board_menu.h': '''#pragma once
#include <Arduino.h>
enum : uint8_t { MENU_KEY_A = 1, MENU_KEY_B = 2, MENU_KEY_C = 4 };
constexpr uint32_t MENU_OPEN_HOLD_MS = 1500;
uint8_t menuSerialKeys();
''',
    'Arduino_GFX_Library.h': '#pragma once\nclass Arduino_CO5300;\n',
}
HOST = '''
#include "%s/src/app/input.cpp"
struct BatteryStatus { int v; };
extern "C" uint32_t host_ms = 1000;
HostSerial Serial;
static int fingers = 0, fx[2], fy[2]; static unsigned keys = 0; static bool menuOpen = false, dots = false, stretched = false, hidden = false;
RawKeys boardReadKeys() { return RawKeys{(keys & 1) != 0, (keys & 2) != 0, (keys & 4) != 0}; }
bool boardRotationFlipped() { return true; }  // (keys a, b, c are A, B, C)
int touchReadAll(int *xs, int *ys, int n) { for (int i = 0; i < fingers && i < n; i++) xs[i] = fx[i], ys[i] = fy[i]; const int k = fingers; fingers = 0; return k; }
void touchWake() {} void touchSleep() {} uint8_t menuSerialKeys() { return 0; }
bool screenMenuOpen() { return menuOpen; } bool screenColourDots() { return dots; } bool screenStretched() { return stretched; } bool screenShutterShown() { return !hidden; }
%s
static bool cameraShutterHeld() { return false; } static bool downloadPressC() { return false; }
%s
extern "C" __declspec(dllexport) void host_report(int n, int x0, int y0, int x1, int y1) { fingers = n; fx[0] = x0; fx[1] = x1; fy[0] = y0; fy[1] = y1; }
static const bool begun = (inputBegin(), true);
extern "C" __declspec(dllexport) void host_photo(int photo) { inputSetPhoto(photo); }
extern "C" __declspec(dllexport) void host_screen(int colourDots, int stretch, int hide) { dots = colourDots != 0; stretched = stretch != 0; hidden = hide != 0; }
extern "C" __declspec(dllexport) int host_colour(void) { return inputTakeColourTap(); }
extern "C" __declspec(dllexport) int host_labels(void) { const PhotoKeys k = inputPhotoKeys(); return k.onB | k.backOnC << 1 | (!hidden && !stretched) << 2 | inputBackKept() << 3; }
extern "C" __declspec(dllexport) void host_keys(unsigned k) { keys = k; }
extern "C" __declspec(dllexport) void host_menu(int open) { menuOpen = open != 0; }
extern "C" __declspec(dllexport) unsigned host_poll(unsigned ms) { host_ms = ms; inputPoll(); return inputMask(); }
extern "C" __declspec(dllexport) unsigned host_frame(void) { return toyButtons(); }
'''


def function(src, head):
    """A function out of a source file, from `head` to the brace that ends it."""
    at = src.index(head); return src[at:src.index('\n}\n', at) + 3]


def build(app=APP, name='touch', out=None):
    out = out or tempfile.mkdtemp(prefix='t_touch_')
    for f, text in STUBS.items(): open(os.path.join(out, f), 'w').write(text)
    ino = open(app + '/pix.ino', encoding='utf-8').read()
    tap = re.search(r'^constexpr int MIN_TAP_FRAMES.*$', ino, re.M).group(0)
    body = ino[ino.index('constexpr int SLIDE_MIN_FRAMES'):]
    body = body[:body.index('\n}\n') + 3]
    # where the dots, the "Photo" button and the toy's little camera are: screen.cpp's own functions and numbers
    code = open(app + '/src/app/screen.cpp', encoding='utf-8').read(); head = open(app + '/src/app/screen.h', encoding='utf-8').read()
    places = 'constexpr int PICTURE_SIZE = 128, BOARD_FRAME_PICTURE = 384;\n' + '\n'.join(re.findall(r'^constexpr int (?:PHOTO_BUTTON_W|DOT_BELOW).*$', code, re.M)) + '\n' + ''.join(
        function(code, f) for f in ('int screenDotAt(', 'bool screenPhotoButtonAt(', 'bool screenCameraIconAt('))
    open(out + '/host.cpp', 'w', encoding='utf-8').write(HOST % (app.replace('\\', '/'), places, tap + '\n' + body))
    screen = '#pragma once\nbool screenMenuOpen(); bool screenColourDots(); bool screenStretched(); bool screenShutterShown(); int screenDotAt(int x, int y);\n' \
             'bool screenPhotoButtonAt(int x, int y); bool screenCameraIconAt(int x, int y);\n' \
             + re.search(r'^constexpr int DOT_COUNT.*$', head, re.M).group(0) + '\n' + function(head, 'constexpr int screenDotX(')
    # screen.h is found beside input.cpp: a copy of input.cpp among the stubs takes ours instead
    src = open(app + '/src/app/input.cpp', encoding='utf-8').read()
    open(out + '/screen.h', 'w').write(screen)
    core = '#pragma once\n#include <Arduino.h>\nconstexpr unsigned PIX_KEY_A = 1, PIX_KEY_B = 2, PIX_KEY_C = 4, PIX_KEY_SHUTTER = 8;\n' \
           + re.search(r'^enum \{\n    PIX_PHOTO_UNKNOWN.*?^\};$', open(HERE + '/pc_core/pix_machine.h', encoding='utf-8').read(), re.M | re.S).group(0) + '\n'
    open(out + '/core.h', 'w').write(core)
    open(out + '/input.h', 'w', encoding='utf-8').write(open(app + '/src/app/input.h', encoding='utf-8').read())
    open(out + '/input.cpp', 'w', encoding='utf-8').write(src)
    text = open(out + '/host.cpp', encoding='utf-8').read().replace('"%s/src/app/input.cpp"' % app.replace('\\', '/'), '"input.cpp"')
    open(out + '/host.cpp', 'w', encoding='utf-8').write(text)
    dll = '%s/%s.dll' % (out, name)
    r = subprocess.run([sys.executable, '-m', 'ziglang', 'c++', '-O1', '-std=c++20', '-nostdlib++', '-fno-exceptions', '-fno-rtti', '-fno-threadsafe-statics', '-shared', '-target', 'x86_64-windows-gnu', '-I', out,
                        '-o', dll, out + '/host.cpp'], capture_output=True, text=True)
    if r.returncode: sys.exit(r.stderr[:3000])
    return dll


class Touch:
    """The board's touch code: `run(ms, finger)` goes on to time ms (finger(ms) -> x, (x, y), a list of two xs, or None), a toy frame every
    1/75 s (slower with `speed` under 1); returns the buttons of each frame. The touch chip reports every `rate` ms, the code polls every 5.
    `each(buttons)` is called for every toy frame, `photo` (PHOTO[...]) is what the toy's shutter would do, `keys` the board's keys (a bit each)."""
    base = 1000             # the code keeps its state for good: each new Touch starts 2 s after the last one ended
    def __init__(self, dll, rate=12, speed=1.0):
        self.d = ctypes.CDLL(dll); self.t = self.f = self.next = 0; self.rate, self.speed = rate, speed; Touch.base += 2000
    def run(self, until, finger, each=None):
        out = []
        while self.t < until:
            self.t += 1; Touch.base += 1
            if self.t >= self.next:
                self.next += self.rate; x = finger(self.t)
                if x is not None:
                    at = [(v, 240) for v in x] if isinstance(x, list) else [x if isinstance(x, tuple) else (x, 240)]
                    self.d.host_report(len(at), int(at[0][0]), int(at[0][1]), int(at[-1][0]), int(at[-1][1]))
            if self.t % 5 == 0: self.d.host_poll(Touch.base)
            if self.t * 75 * self.speed / 1000 >= self.f + 1:
                self.f += 1; m = self.d.host_frame() & 15; out.append(m)
                if each: each(m)
        return out


def slide(t0, ms, way): return lambda t: None if not t0 <= t <= t0 + ms else (440 - 400 * (t - t0) / ms if way < 0 else 40 + 400 * (t - t0) / ms)


def runs(frames):
    out = []
    for m in frames:
        if out and out[-1][0] == m: out[-1][1] += 1
        else: out.append([m, 1])
    return ' '.join('%s:%d' % (('.', 'A', 'B', 'AB', 'C', 'AC', 'BC', 'ABC')[m], n) for m, n in out if m)


def counts(frames, way):
    """The toy's rule for a slide."""
    order = (0, 1, 2) if way > 0 else (2, 1, 0); down = [[i for i, m in enumerate(frames) if m >> k & 1] for k in order]
    if not all(down): return False
    a, b, c = down
    return min(len(a), len(b), len(c)) >= 3 and a[0] < b[0] < c[0] and a[-1] < c[0] and b[0] - a[0] <= 15 and c[0] - b[0] <= 15


PHOTO = dict(unknown=-1, no=0, view=1, busy=2, first=3, keys=4, icon=5)      # pix_machine.h's PIX_PHOTO_*
NAMES = ('.', 'A', 'B', 'AB', 'C', 'AC', 'BC', 'ABC')


def presses(frames):
    """The buttons in the order they come down, without their lengths: 'A B', 'S' is the shutter."""
    out = [k for k in (NAMES[m & 7].strip('.') + ('S' if m & 8 else '') for m in frames)]
    return ' '.join(k for i, k in enumerate(out) if k and (not i or out[i - 1] != k)) or '-'


def shutter(dll):
    """What the keys and the glass are. Each case: the toy's state, what is done, what the toy must see."""
    bad = 0; MID, TOP, ICON, LEFT, RIGHT = (240, 250), (240, 24), (75, 400), (80, 250), (400, 250)
    def tap(at, ms=80): return lambda t: at if 100 <= t <= 100 + ms else None
    def case(name, want, photo, finger=lambda t: None, keys=(), then=None, dots=0, stretch=0, hide=0, ms=1500, colour=-1):
        """keys: (from ms, to ms, mask); then: {ms: the toy's state from there on}"""
        nonlocal bad
        t = Touch(dll); d = t.d; d.host_photo(PHOTO[photo]); d.host_screen(dots, stretch, hide); d.host_colour(); out = []
        for now in range(5, ms, 5):
            if then and now in then: d.host_photo(PHOTO[then[now]])
            d.host_keys(sum(k for a, b, k in keys if a <= now < b)); out += t.run(now, finger)
        got = presses(out); took = d.host_colour(); good = got == want and took == colour; bad += not good
        d.host_photo(0); d.host_screen(0, 0, 0); d.host_keys(0); t.run(ms + 300, lambda t: None)
        print('  %-62s %-6s%s' % (name, got, '' if good else '  WRONG, wanted %s%s' % (want, '' if took == colour else ' and colour %d, not %d' % (colour, took))))
    for stretch in (0, 1):
        o = dict(stretch=stretch); print('the shutter, %s' % ('the picture over the whole panel' if stretch else 'the picture with its frame'))
        case('camera: key B', 'S', 'view', keys=[(100, 180, 2)], **o); case('camera: the middle of the glass', 'S', 'view', tap(MID), **o)
        case('camera: key C goes back', 'C', 'view', keys=[(100, 180, 4)], **o); case('camera: the right third goes back', 'C', 'view', tap(RIGHT), **o)
        case('camera: a colour dot', '-', 'view', tap((240, 84)), dots=1, colour=2, **o)
        case('camera: just above the last dot (30 December: it left the camera)', '-', 'view', tap((376, 30)), dots=1, colour=4, **o)
        case('camera: a little below the last dot', '-', 'view', tap((376, 130)), dots=1, colour=4, **o)
        case('camera: white, a finger low on it (it was C)', '-', 'view', tap((330, 170)), dots=1, colour=3, **o)
        case('saving, the dots away: a tap on white is nothing', '-', 'busy', tap((330, 84)), then={800: 'view'}, ms=2500, **o)
        case('saving, the dots away: the right third is still C', 'C', 'busy', tap(RIGHT), then={800: 'view', 1100: 'no'}, **o)
        case('camera: beside the first dot', '-', 'view', tap((20, 70)), dots=1, colour=0, **o)
        case('camera: under the dots, the right third goes back', 'C', 'view', tap(RIGHT), dots=1, **o)
        case('camera: a dot while it saves a photo', '-', 'busy', tap((376, 30)), dots=1, colour=4, **o)
        case('a camera view with work for B, dots: the top', '-' if stretch else 'S', 'keys', tap(TOP), dots=1, colour=2 if stretch else -1, **o)
        case('camera: a finger that wanders off the middle', 'S', 'view', lambda t: (240 + (t - 100) // 2, 250) if 100 <= t <= 500 else None, **o)
        case('camera: key B, the photo begins while it is held', 'S', 'view', keys=[(100, 600, 2)], then={200: 'busy'}, **o)
        case('saving: C is kept for the view that comes back', 'C', 'busy', keys=[(100, 180, 4)], then={800: 'view', 1100: 'no'}, **o)
        case('saving: the toy does not take the first C', 'C C', 'busy', keys=[(100, 180, 4)], then={800: 'view', 1600: 'no'}, ms=2500, **o)
        case('saving: C, and the toy ends in the room', '-', 'no', keys=[(100, 180, 4)], then={50: 'busy', 800: 'no'}, **o)
        case('camera: C in the first moment of the view', 'C', 'busy', keys=[(850, 940, 4)], then={800: 'view', 1100: 'no'}, **o)
        case('saving: B is not kept', 'B', 'busy', keys=[(100, 180, 2)], then={800: 'view'}, **o)
        case('saving for ever: C goes to the toy after all', 'C', 'busy', keys=[(27000, 27100, 4)], ms=27500, **o)
        case('set-up: key B takes the picture', 'S', 'first', keys=[(100, 180, 2)], **o)
        case('room: key B is B', 'B', 'icon', keys=[(100, 180, 2)], **o); case('room: key C is C', 'C', 'icon', keys=[(100, 180, 4)], **o)
        case('room: the "Photo" button' if not stretch else 'room: no button there', 'B' if stretch else 'S', 'icon', tap(TOP), **o)
        case("room: the toy's little camera", 'S', 'icon', tap(ICON), **o)
        case('room: a slide that begins on it', 'A B C', 'icon', lambda t: (75 + 365 * (t - 100) / 250, 400 - (t - 100) / 5) if 100 <= t <= 350 else None, **o)
        case('no photo now: the same place is A', 'A', 'no', tap(ICON), **o); case('no photo now: the "Photo" button is there all the same' if not stretch else 'no photo now: the top is B', 'B' if stretch else 'S', 'no', tap(TOP), **o)
        case('camera: the top is the shutter' if not stretch else 'saving, the dots away: above them is nothing', '-' if stretch else 'S', 'view', tap(TOP), **o)
        case('another Pix: the top is the shutter', 'S', 'unknown', tap(TOP), **o); case('another Pix: key B is B', 'B', 'unknown', keys=[(100, 180, 2)], **o)
        case('a camera view with work for B: key B is B', 'B', 'keys', keys=[(100, 180, 2)], **o); case('a camera view with work for B: the top', 'S', 'keys', tap(TOP), **o)
        case('all three keys', 'ABC', 'no', keys=[(100, 400, 7)], **o)
    print('the shutter button hidden')
    o = dict(hide=1)
    case('no photo now: the top is B', 'B', 'no', tap(TOP), **o); case('room: the top is B', 'B', 'icon', tap(TOP), **o); case("room: the toy's little camera", 'S', 'icon', tap(ICON), **o)
    case('camera: key B', 'S', 'view', keys=[(100, 180, 2)], **o); case('camera: above the dots is theirs', '-', 'view', tap(TOP), dots=1, colour=2, **o)
    case('another Pix: the top is the shutter', 'S', 'unknown', tap(TOP), **o); case('another Pix: above the dots is theirs', '-', 'unknown', tap(TOP), dots=1, colour=2, **o)
    return bad


if __name__ == '__main__':
    dll = build(); bad = 0
    for speed in (1.0, 0.7):
        print('the toy at %.1f of real time' % speed)
        for ms in (30, 40, 60, 80, 100, 150, 250, 400, 600):
            ok = 0; ex = ''
            for way in (-1, 1):
                for start in range(0, 12, 2):
                    t = Touch(dll, speed=speed); f = t.run(ms + 400, slide(100 + start, ms, way)); ok += counts(f, way); ex = runs(f)
            print('  slide %3d ms: %2d of 12 count, the last one %s' % (ms, ok, ex)); bad += ok < 12 and 40 <= ms <= 400
        for ms in (15, 40, 80, 200):
            t = Touch(dll, speed=speed); f = t.run(ms + 400, lambda t: 240 if 100 <= t <= 100 + ms else None); print('  tap %3d ms: %s' % (ms, runs(f)))
        t = Touch(dll, speed=speed); f = t.run(1200, lambda t: 160 + (3 if t // 40 % 2 else -3) if 100 <= t <= 900 else None); print('  a finger resting on the line: %s' % runs(f)); bad += len(runs(f).split()) != 1
        t = Touch(dll, speed=speed); f = t.run(900, lambda t: [60, 420] if 100 <= t <= 500 else None); print('  two fingers: %s' % runs(f))
    bad += shutter(dll)
    print('all as wanted' if not bad else '%d lines are not as wanted' % bad); sys.exit(bad != 0)
