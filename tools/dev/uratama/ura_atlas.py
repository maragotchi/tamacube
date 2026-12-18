"""Every picture the code loads ($49/$4A/$4B then a draw call), decoded: python ura_atlas.py <rom> <out.png> [catalog.json]"""
import sys, re, json
from PIL import Image, ImageDraw
from ura_gfx import strip, full_screen
r = open(sys.argv[1], 'rb').read()
def rd(a, bank=0): return r[a & 0x7FFF] if a >= 0xC000 else r[(bank << 15) | (a & 0x7FFF)]
def kind_of(target, depth=0):
    """('full',) or ('strip', columns) or None, from the start of the draw routine"""
    if target is None or depth > 3: return None
    if target in (0xD4DC, 0xD4A9, 0xD4B8, 0xD4AE): return ('full',)
    a = target
    for _ in range(6):
        op = rd(a)
        if op == 0xA9 and rd(a + 2) == 0x85 and rd(a + 3) == 0x47: return ('strip', rd(a + 1) + 1)
        if op in (0xA0, 0xA2, 0xA9): a += 2; continue
        if op in (0x85, 0x84, 0x86): a += 2; continue
        if op in (0x4C, 0x20): return kind_of(rd(a + 1) | rd(a + 2) << 8, depth + 1)
        if op in (0xD0, 0xF0, 0x90, 0xB0, 0x10, 0x30): return None
        break
    return None
pat = re.compile(rb'\xa9(.)\x85\x49\xa9(.)\x85\x4a\xa9(.)\x85\x4b', re.S)
items = {}
for m in pat.finditer(r):
    lo, hi, bk = (m.group(i)[0] for i in (1, 2, 3))
    off = (bk << 15) | ((hi << 8 | lo) & 0x7FFF)
    tail = r[m.end():m.end() + 24]; call = None
    k = 0
    while k < len(tail) - 2:
        if tail[k] in (0x20, 0x4C): call = tail[k + 1] | tail[k + 2] << 8; break
        k += 1
    kd = kind_of(call)
    if kd and off not in items: items[off] = {'off': off, 'kind': kd[0], 'cols': kd[1] if kd[0] == 'strip' else 32, 'site': m.start(), 'call': call}
items = sorted(items.values(), key=lambda i: i['off'])
print(len(items), 'pictures:', sum(1 for i in items if i['kind'] == 'full'), 'full screens,', sum(1 for i in items if i['kind'] == 'strip'), 'strips')
if len(sys.argv) > 3: json.dump(items, open(sys.argv[3], 'w'), indent=0)
S = 3; cell_w, cell_h = 34 * S, 32 * S + 12
cols = 12; rows = (len(items) + cols - 1) // cols
W = Image.new('RGB', (cols * cell_w, rows * cell_h), (90, 90, 90)); dr = ImageDraw.Draw(W)
for n, it in enumerate(items):
    o = it['off']
    im = full_screen(r[o:o + 128]) if it['kind'] == 'full' else strip(r[o:o + 2 * it['cols']], it['cols'])
    im = im.convert('RGB').resize((im.width * S, im.height * S), Image.NEAREST)
    x, y = (n % cols) * cell_w, (n // cols) * cell_h
    W.paste(im, (x + 2, y + 12)); dr.text((x + 2, y), '%05X' % o, fill=(255, 255, 0))
W.save(sys.argv[2])
