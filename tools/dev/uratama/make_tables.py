"""Makes firmware/tama/src/uratama/ura_tables.h from BrickEmuPy's TamagotchiUratama_v16.0.svg (github.com/azya52/BrickEmuPy, CC0 1.0;
the file is not in this project): where each of the 960 dots sits in LCD RAM, and the ten icons reduced to 48 x 48, two bits a pixel,
the same way as the Tama-Go and first-generation icon sets (the icons keep their sizes to each other: the largest is 47 px).
    python make_tables.py TamagotchiUratama_v16.0.svg"""
import re, sys, numpy as np
from matplotlib.path import Path
svg = open(sys.argv[1]).read()
ORDER = ['114_3', '114_4', '114_5', '114_6', '114_7', '119_7', '119_6', '119_5', '119_4', '119_3']   # top L->R, bottom L->R
def block(sid):
    i = svg.index('id="%s"' % sid); st = svg.rfind('<', 0, i)
    return svg[st:svg.index('</g>', st)] if svg[st + 1] == 'g' else svg[st:svg.index('>', st) + 1]
def subpaths(d):
    toks = re.findall(r'[A-Za-z]|-?[\d.]+(?:e-?\d+)?', d); out = []; cur = []; x = y = 0; i = 0; cmd = None
    def num():
        nonlocal i; v = float(toks[i]); i += 1; return v
    while i < len(toks):
        if toks[i].isalpha(): cmd = toks[i]; i += 1
        if cmd == 'M':
            if cur: out.append(cur)
            x, y = num(), num(); cur = [(x, y)]; cmd = 'L'
        elif cmd == 'L': x, y = num(), num(); cur.append((x, y))
        elif cmd == 'H': x = num(); cur.append((x, y))
        elif cmd == 'V': y = num(); cur.append((x, y))
        elif cmd == 'C':
            p = [(x, y), (num(), num()), (num(), num()), (num(), num())]
            for t in np.linspace(0, 1, 17)[1:]:
                a = (1 - t) ** 3; b = 3 * (1 - t) ** 2 * t; c = 3 * (1 - t) * t * t; e = t ** 3
                cur.append((a * p[0][0] + b * p[1][0] + c * p[2][0] + e * p[3][0], a * p[0][1] + b * p[1][1] + c * p[2][1] + e * p[3][1]))
            x, y = p[3]
        elif cmd in 'Zz':
            if cur: out.append(cur); cur = [cur[0]]
        else: raise ValueError(cmd)
    if len(cur) > 1: out.append(cur)
    return out
def shapes(sid):
    b = block(sid); res = []
    for m in re.finditer(r'<path[^>]*>', b):
        tag = m.group(0); d = re.search(r' d="([^"]+)"', tag).group(1)
        res.append((subpaths(d), 'evenodd' in tag))
    return res
# dot pitch of the face (svg units per LCD dot)
xs = sorted(set(round(float(v)) for v in re.findall(r'<path id="\d+_\d" d="M([\d.]+) [\d.]+H', svg)))
pitch = np.median(np.diff([v for v in xs]))
scale = 8.0 / pitch                                    # board px per svg unit (one LCD dot = 8 px)
FIT = None                                             # set below: one shared factor so the largest icon is 48 px
SS = 8                                                 # supersampling
def raster(sid):
    sh = shapes(sid); pts = np.array([p for s, _ in sh for sp in s for p in sp])
    x0, y0 = pts.min(0); x1, y1 = pts.max(0); cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    n = 48 * SS; g = (np.arange(n) + 0.5) / SS - 24
    X, Y = np.meshgrid(cx + g / scale, cy + g / scale); P = np.c_[X.ravel(), Y.ravel()]
    ink = np.zeros(n * n, bool)
    for subs, eo in sh:
        if True:  # even-odd everywhere: the holes in these shapes run the same way as their outlines
            acc = np.zeros(n * n, int)
            for sp in subs: acc += Path(sp).contains_points(P)
            ink |= acc % 2 == 1
        else:  # nonzero: one compound path
            verts = []; codes = []
            for sp in subs:
                verts += sp; codes += [Path.MOVETO] + [Path.LINETO] * (len(sp) - 1)
            ink |= Path(verts, codes).contains_points(P)
    cov = ink.reshape(48, SS, 48, SS).mean((1, 3))
    return np.round(cov * 3).astype(int), (x1 - x0) * scale, (y1 - y0) * scale
def bbox(sid):
    pts = np.array([p for s, _ in shapes(sid) for sp in s for p in sp]); return (pts.max(0) - pts.min(0)) * scale
big = max(max(bbox(s)) for s in ORDER); scale *= 47.0 / big
arts = []
for sid in ORDER:
    a, w, h = raster(sid); arts.append(a); print(sid, 'size on board %.0f x %.0f px' % (w, h), file=sys.stderr)

# ---- the dot map: element "byte_bit" is a square; its column / row on the 32 x 30 grid
d = svg[svg.index('id="display"'):]
dots = {}
for m in re.finditer(r'<path id="(\d+)_(\d)" d="M([\d.]+) ([\d.]+)H([\d.]+)V([\d.]+)H', d):
    x0, y0, x1, y1 = map(float, m.group(3, 4, 5, 6)); dots[(int(m.group(1)), int(m.group(2)))] = (min(x0, x1), min(y0, y1))
def cluster(vals):
    vals = sorted(vals); out = [[vals[0]]]
    for v in vals[1:]:
        if v - out[-1][-1] > 8: out.append([v])
        else: out[-1].append(v)
    return [sum(c) / len(c) for c in out]
cx = cluster([v[0] for v in dots.values()]); cy = cluster([v[1] for v in dots.values()])
assert (len(cx), len(cy), len(dots)) == (32, 30, 960), (len(cx), len(cy), len(dots))
grid = [[None] * 32 for _ in range(30)]
for (a, b), (x, y) in dots.items():
    gx = min(range(32), key=lambda i: abs(cx[i] - x)); gy = min(range(30), key=lambda i: abs(cy[i] - y))
    assert grid[gy][gx] is None; grid[gy][gx] = a * 8 + b
out = ['// Made by tools/dev/uratama/make_tables.py from BrickEmuPy\'s TamagotchiUratama_v16.0.svg (github.com/azya52/BrickEmuPy, CC0 1.0):',
       '// do not edit by hand. The SVG is not in this project.', '#pragma once', '#include <stdint.h>', '',
       '// URA_DOT[y][x] = LCD RAM byte * 8 + bit of the dot at column x, row y of the 32 x 30 picture', 'static const uint16_t URA_DOT[30][32] = {']
for row in grid: out.append('  {' + ','.join(str(v) for v in row) + '},')
out += ['};', '',
        '// The ten icons as the SVG draws them (top row left to right, then the bottom row): 48 x 48, two bits a pixel (0 nothing, 3 full,',
        '// 1 and 2 the soft edge), 12 bytes a row, the leftmost pixel in the top two bits of the first byte (iconArtPixel in app/tamago.h).',
        '// SVG elements: ' + ' '.join(ORDER), 'static const uint8_t URA_ICON_ART[10][48][12] = {']
for ic in arts:
    out.append('  {')
    for r in range(48):
        bs = []
        for k in range(12):
            v = 0
            for j in range(4): v = (v << 2) | int(ic[r][4 * k + j])
            bs.append('0x%02x' % v)
        out.append('    {' + ','.join(bs) + '},')
    out.append('  },')
out.append('};')
import os
dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'firmware', 'tama', 'src', 'uratama', 'ura_tables.h')
open(dst, 'w', newline='\n').write('\n'.join(out) + '\n'); print('wrote', os.path.normpath(dst))
