"""Uratama in English: the text screens repainted (a ROM patch, no firmware change).
   python ura_english.py <jp rom> <out rom> <preview.png>
Letters: A-Z from Bandai's Tamagotchi Friends (EU) name entry (friends_font.json, cut from its screens on the PC core); ! ? . from the
Uratama's own screens. Each screen: its Japanese lines (bands of rows, top to bottom) get English, or None to keep the line (pictures)."""
import sys, json
from PIL import Image
from ura_gfx import full_screen, encode_full

F = {k: v['rows'] for k, v in json.load(open('friends_font.json')).items()}

def cut(img, x0, y0, x1, y1):
    rows = [''.join('#' if img.getpixel((x, y)) == 0 else '.' for x in range(x0, x1 + 1)) for y in range(y0, y1 + 1)]
    cols = [x for x in range(len(rows[0])) if any(r[x] == '#' for r in rows)]
    return [r[min(cols):max(cols) + 1] for r in rows]

def font_from_rom(rom):
    wait = full_screen(rom[0x775A9:0x775A9 + 128])      # "ちょっと まってね!" : the ! ends line 2
    bye = full_screen(rom[0x75372:0x75372 + 128])       # "おわかれ?" : the ? ends line 1
    F['!'] = cut(wait, 28, 8, 31, 13)
    F['?'] = cut(bye, 26, 2, 31, 7)
    # the dot: one dot at the bottom of the letter cell
    F['.'] = ['.', '.', '.', '.', '.', '#']
    F['-'] = ['...', '...', '###', '...', '...', '...']
    F["'"] = ['#', '#', '.', '.', '.', '.']

def glyph(ch):
    g = F[ch]
    h = len(g)
    return ['.' * len(g[0])] * (6 - h) + g if h < 6 else g[-6:] if h > 6 else g

def text_width(s, gap):
    w = 0
    for i, ch in enumerate(s):
        w += 3 if ch == ' ' else len(glyph(ch)[0])
        if i: w += gap
    return w

def draw(img, s, x, y, room):
    """draws s with its top at y from x, in `room` columns: 1 dot between letters, 0 where needed and the letters do not touch"""
    gaps = [1] * (len(s) - 1)
    over = text_width(s, 1) - room
    for i in range(len(s) - 1):          # close up pairs whose facing columns share no row (no letters run together)
        if over <= 0: break
        a, b = s[i], s[i + 1]
        if a == ' ' or b == ' ': gaps[i] = 0; over -= 1; continue
        ga, gb = glyph(a), glyph(b)
        if not any(ga[r][-1] == '#' and (gb[r][0] == '#' or (r and gb[r - 1][0] == '#') or (r < 5 and gb[r + 1][0] == '#')) for r in range(6)):
            gaps[i] = 0; over -= 1
    if over > 0: raise SystemExit('too wide: %r (%d over)' % (s, over))
    for i, ch in enumerate(s):
        if ch != ' ':
            g = glyph(ch)
            for r in range(6):
                for c in range(len(g[0])):
                    if g[r][c] == '#' and 0 <= x + c < 32 and 0 <= y + r < 30: img.putpixel((x + c, y + r), 0)
        x += (3 if ch == ' ' else len(glyph(ch)[0])) + (gaps[i] if i < len(gaps) else 0)

def bands(img):
    out = []; cur = None
    for y in range(30):
        xs = [x for x in range(32) if img.getpixel((x, y)) == 0]
        if xs:
            if cur and y == cur[1] + 1: cur[1] = y; cur[2] = min(cur[2], min(xs)); cur[3] = max(cur[3], max(xs))
            else: cur = [y, y, min(xs), max(xs)]; out.append(cur)
    return out

# ---- 7-row words in bottom-half column order (2 bytes a column: byte 1 = rows 0-7, byte 0 = rows 8-14, bit 0 at the top)
def colbot(b0, b1): return [(b1 >> k) & 1 for k in range(8)] + [(b0 >> k) & 1 for k in range(7)]
def bar_word(out, off, word, room):
    """the BOY/GIRL bar: black bar rows 6-14, white letters; the symbol on the right is kept"""
    cols = [colbot(out[off + 2 * c], out[off + 2 * c + 1]) for c in range(32)]
    for c in range(room):
        for y in range(7, 14): cols[c][y] = 1
    img = Image.new('1', (32, 30), 1); draw(img, word, 1, 0, room - 1)
    for c in range(32):
        for y in range(6):
            if img.getpixel((c, y)) == 0: cols[c][8 + y] = 0
    for c in range(32):
        d = cols[c]
        out[off + 2 * c + 1] = sum(d[k] << k for k in range(8)); out[off + 2 * c] = sum(d[8 + k] << k for k in range(7))

# ---- name entry letters: pointer table at 0x457DC (lo, hi, bank), 6 columns of 1 byte (bit 0 = top row), codes 1.. are あいうえお...
def name_font(out):
    for i, ch in enumerate('ABCDEFGHIJKLMNOPQRSTUVWXYZ'):
        lo, hi, bk = out[0x457DC + 3 * (i + 1):0x457DC + 3 * (i + 1) + 3]
        off = (bk << 15) | ((hi << 8 | lo) & 0x7FFF)
        g = glyph(ch); w = len(g[0]); x0 = (5 - w) // 2
        for c in range(6):
            out[off + c] = sum(1 << (1 + r) for r in range(6) if 0 <= c - x0 < w and g[r][c - x0] == '#')

# ---- word strips: (offset, columns, 'bot' = left to right / 'top' = right to left on screen, [English choices, first that fits])
from ura_gfx import col_dots
def strip_get(out, off, n, fmt):
    img = Image.new('1', (32, 30), 1)
    for c in range(n):
        d = colbot(out[off + 2 * c], out[off + 2 * c + 1]) if fmt == 'bot' else col_dots(out[off + 2 * c], out[off + 2 * c + 1])
        x = c if fmt == 'bot' else n - 1 - c
        for y in range(15):
            if d[y]: img.putpixel((x, y), 0)
    return img
def strip_put(out, off, n, fmt, img):
    for c in range(n):
        x = c if fmt == 'bot' else n - 1 - c
        d = [1 if img.getpixel((x, y)) == 0 else 0 for y in range(15)]
        if fmt == 'bot':
            out[off + 2 * c + 1] = sum(d[k] << k for k in range(8)); out[off + 2 * c] = sum(d[8 + k] << k for k in range(7))
        else:
            out[off + 2 * c] = sum(d[6 - k] << k for k in range(7)); out[off + 2 * c + 1] = sum(d[14 - k] << k for k in range(8))
def strip_word(out, off, n, fmt, choices, align='left'):
    img = strip_get(out, off, n, fmt)
    ys = [y for y in range(15) if any(img.getpixel((x, y)) == 0 for x in range(n))]
    runs = []                                   # the text is the tallest run of rows; stray dots elsewhere stay
    for y in ys:
        if runs and y == runs[-1][1] + 1: runs[-1][1] = y
        else: runs.append([y, y])
    y0, y1 = max(runs, key=lambda r: r[1] - r[0])
    for y in range(y0, y1 + 1):
        for x in range(n): img.putpixel((x, y), 1)
    for en in choices:
        try:
            w = text_width(en, 1); x = 0 if align == 'left' else max(0, (n - w) // 2)
            draw(img, en, x, y1 - 5, n - x); break
        except SystemExit: continue
    else: raise SystemExit('%05X: nothing fits %r' % (off, choices))
    strip_put(out, off, n, fmt, img)

WORDS = [
    # family (who is on the family screen)
    (0x762F4, 32, 'bot', ['MOTHER', 'MOM']), (0x76334, 32, 'bot', ['FATHER', 'DAD']),
    (0x763B4, 32, 'bot', ['GRANDPA', 'GRAMPS', 'GRAMP']), (0x76374, 32, 'bot', ['GRANDMA', 'GRAN']),
    (0x763F4, 32, 'bot', ['G-GRAN', 'GGRAN']), (0x76434, 32, 'bot', ['G-GRAMP', 'GGPA']),
    # how the last one left
    (0x75E74, 32, 'bot', ['HUNGER', 'UNFED']), (0x75EB4, 32, 'bot', ['OLD AGE', 'AGE']),
    # game results
    (0x753F2, 32, 'top', ['REALLY?', 'SURE?'], 'centre'), (0x75A32, 32, 'top', ['TOO BAD', 'AWW..'], 'centre'),
    (0x75A72, 32, 'top', ['NOT YET', 'MORE!'], 'centre'), (0x75AB2, 32, 'top', ['ALMOST!', 'CLOSE!'], 'centre'),
    (0x75AF2, 32, 'top', ['YAY!'], 'centre'),
    # the tribes
    (0x76674, 27, 'top', ['MAME']), (0x766AA, 27, 'top', ['MEME']), (0x766E0, 27, 'top', ['KUCHI']),
    # where it lives / goes
    (0x7674C, 27, 'bot', ['URA']), (0x76782, 27, 'bot', ['KINDY', 'TOTS']),
    # jobs
    (0x768D5, 27, 'bot', ['FAIR']), (0x7690B, 27, 'bot', ['COMIC']), (0x76941, 27, 'bot', ['CIRCUS', 'CLOWN', 'SHOW']),
    (0x76977, 27, 'bot', ['MANGA', 'ART']), (0x769AD, 27, 'bot', ['TOYS']), (0x769E3, 27, 'bot', ['ENKA']),
    (0x76A19, 27, 'bot', ['BAND']), (0x76A4F, 27, 'bot', ['GEMS']), (0x76A85, 27, 'bot', ['DANCE', 'DISCO']),
    (0x76ABB, 27, 'bot', ['MAGIC']), (0x76AF1, 27, 'bot', ['QUEST', 'HERO']), (0x76B27, 27, 'bot', ['GYM']),
    (0x76B5D, 27, 'bot', ['FIGHT']), (0x76B93, 27, 'bot', ['FIRE']), (0x76BC9, 27, 'bot', ['BUILD']),
    (0x76BFF, 27, 'bot', ['BIBS']), (0x76C35, 27, 'bot', ['ALARM', 'BELL']), (0x76C6B, 27, 'bot', ['SMILE']),
    (0x76CA1, 27, 'bot', ['CHEER', 'YELL']), (0x76CD7, 27, 'bot', ['LIGHT']),
]

MENU = 'menu'   # text from x=5: the game's cursor arrow is in columns 0-3
# offset: (layout, [English per band, None keeps it])
SCREENS = {
    0x74026: (MENU, ['MEAL', 'CAKE', 'COOK']),
    0x740A6: (MENU, ['NEWS', 'MAIL']),
    0x741A6: (MENU, ['^BUY?', 'YES', 'NO']),
    0x74226: (MENU, ['^DATE?', 'YES', 'NO']),
    0x742A6: (MENU, ['^SOUND', 'ON', 'OFF']),
    0x74326: ('centre', ['NAME', 'ME!']),
    0x743A6: ('centre', ['YOUR', 'B-DAY', None]),
    0x74426: (MENU, ['LOAD', 'RESET']),
    0x744A6: ('left', ['FOOD', 'HAPPY']),
    0x74726: (MENU, ['JOKE', 'HUNT', 'CHOP']),
    0x74986: ('centre', ['LINK', 'FAIL', None]),
    0x74A86: ('centre', ['LINK', 'ING..', None]),
    0x74C06: ('centre', ['READY', None]),
    0x75106: ('centre', ['HERE!', None]),
    0x752F2: (MENU, ['PALS', 'KIN', 'TOMB']),
    0x75372: (MENU, ['^BYE?', 'YES', 'NO']),
    0x75472: ('centre', ['PALS', 'LIST', 'FULL!']),
    0x76DA3: (MENU, ['COOK', 'AGAIN']),
    0x76E23: ('centre', ['JOB?']),
    0x76EA3: ('left', ['TRY', 'SUITS', 'YOU!']),
    0x76F23: (MENU, ['JOB', 'UP', 'PILL']),
    0x76FA3: (MENU, ['TRIP', 'MISC']),
    0x77023: ('centre', ['SHADE', None]),
    0x770A9: (MENU, ['GAME', 'GIVE', 'GET', 'WED']),
    0x771A9: (MENU, ['FOOD', 'BOX', 'GIFT', 'FEST']),
    0x77229: (MENU, ['ROCK', 'POP', 'ENKA']),
    0x772A9: (MENU, ['TOSS', 'SING']),
    0x77329: (MENU, ['TOWN', 'TRIP']),
    0x773A9: ('centre', ['LOGIN']),
    0x77429: ('centre', ['EXIT']),
    0x77529: ('centre', ['AWAY', 'ON A', 'TRIP']),
    0x775A9: ('centre', ['WAIT', 'A SEC', None]),
}

def translate(rom):
    out = bytearray(rom)
    font_from_rom(rom)
    done = []
    for off, (layout, lines) in SCREENS.items():
        img = full_screen(rom[off:off + 128]).convert('1')
        bs = bands(img)
        if len(bs) != len(lines): raise SystemExit('%05X: %d lines on the screen, %d in the table' % (off, len(bs), len(lines)))
        for (y0, y1, x0, x1), en in zip(bs, lines):
            if en is None: continue
            row = layout
            if en.startswith('^'): en = en[1:]; row = 'centre'     # a title line: not a cursor row, the whole width
            ex0 = 4 if row == MENU else 0
            for y in range(y0, y1 + 1):
                for x in range(ex0, 32): img.putpixel((x, y), 1)
            top = y0 + max(0, (y1 - y0 + 1 - 6 + 1) // 2)
            if row == MENU: x, room = 5, 27
            elif row == 'left': x, room = 0, 32
            else:
                room = 32; x = (32 - min(text_width(en, 1), 32)) // 2
            draw(img, en, x, min(top, 24), room)
        out[off:off + 128] = encode_full(img)
        done.append(off)
    bar_word(out, 0x76534, 'BOY', 18); bar_word(out, 0x764F4, 'GIRL', 20)
    name_font(out)
    for w in WORDS: strip_word(out, *w)
    return bytes(out), done

if __name__ == '__main__':
    rom = open(sys.argv[1], 'rb').read()
    en, done = translate(rom)
    open(sys.argv[2], 'wb').write(en)
    sc = 4; cw = 2 * 32 * sc + 16; ch = 30 * sc + 6; cols = 3
    W = Image.new('RGB', (cols * cw, ((len(done) + cols - 1) // cols) * ch), (70, 70, 70))
    for n, off in enumerate(done):
        a = full_screen(rom[off:off + 128]).convert('RGB').resize((32 * sc, 30 * sc), Image.NEAREST)
        b = full_screen(en[off:off + 128]).convert('RGB').resize((32 * sc, 30 * sc), Image.NEAREST)
        x = (n % cols) * cw; y = (n // cols) * ch
        W.paste(a, (x, y)); W.paste(b, (x + 32 * sc + 4, y))
    W.save(sys.argv[3])
    print(len(done), 'screens in English ->', sys.argv[2])
