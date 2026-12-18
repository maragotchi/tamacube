"""The Uratama's look on the board, cut from the owner's photo of a real Uratama (13 December 2026: "use the first picture as the reference").
   python make_face.py <photo.png> <out dir>
Writes ura_face.h (the 384 x 384 square behind the dots: the photo's star panels and blue bands, the dot panel and icon bands as flat
colours taken from the photo), Uratama.bdr (the 48 px frame: the photo's yellow frame and flowered shell) and face_preview.png."""
import sys, os, struct
import numpy as np
from PIL import Image

photo = Image.open(sys.argv[1]).convert('RGB'); out = sys.argv[2]
P = np.asarray(photo).astype(np.float32)

# where things are in the photo (measured on the 560 x 560 picture) and where they go in the board's 384 x 384 square
XS = [(128.5, 0), (159, 64), (275, 320), (306, 384)]                       # star panel | dot panel | star panel
YS = [(224, 0), (250, 60), (256, 68), (360, 308), (367.5, 318), (397, 384)]  # icons | band | dots | band | icons
def piece(v, pts):
    for (a0, b0), (a1, b1) in zip(pts, pts[1:]):
        if v <= b1: return a0 + (v - b0) * (a1 - a0) / (b1 - b0)
    return pts[-1][0]
def sample(px, py):  # bilinear
    x0, y0 = int(px), int(py); fx, fy = px - x0, py - y0
    return (P[y0, x0] * (1 - fx) * (1 - fy) + P[y0, x0 + 1] * fx * (1 - fy) + P[y0 + 1, x0] * (1 - fx) * fy + P[y0 + 1, x0 + 1] * fx * fy)
face = np.zeros((384, 384, 3), np.float32)
for y in range(384):
    py = piece(y + 0.5, YS)
    for x in range(384):
        face[y, x] = sample(piece(x + 0.5, XS), py)

def pale(region):  # the panel's own colour: the median of its light pixels (no ink, no shine)
    px = region.reshape(-1, 3); light = px[(px.sum(1) > 560) & (px.sum(1) < 735)]
    return np.median(light, 0)
dot_bg = pale(P[262:355, 165:270]); band_bg = pale(P[226:248, 132:300])
ink_px = P[262:355, 165:270].reshape(-1, 3); ink = np.median(ink_px[(ink_px[:, 2] - ink_px[:, 0] > 90)], 0)
face[68:308, 64:320] = dot_bg          # the dot panel (the photo's Mametchi goes)
face[0:60, :] = band_bg; face[318:384, :] = band_bg   # the icon bands (the printed icons are drawn by the board)
face = face * (226.0 / dot_bg.mean())    # the photo is in shade under its glass: the panel lifted to a lit screen's grey-white
face = np.clip(face, 0, 255).astype(np.uint8)
dot_bg = dot_bg * (226.0 / dot_bg.mean())
print('dot panel', dot_bg.astype(int), 'icon bands', band_bg.astype(int), 'ink', ink.astype(int))

def rgb565(c): r, g, b = (int(v) for v in c); return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
with open(os.path.join(out, 'ura_face.h'), 'w') as f:
    f.write('// Made by tools/dev/uratama/make_face.py from the owner\'s photo of a real Uratama (13 December 2026): the 384 x 384 square behind\n'
            '// the dots, RGB565. Not drawn by hand: the star panels and bands are the photo\'s, the flat parts its own colours.\n#pragma once\n#include <stdint.h>\n')
    f.write('constexpr uint16_t URA_FACE_INK = 0x%04X, URA_FACE_PANEL = 0x%04X;\n' % (rgb565(ink), rgb565(dot_bg)))
    f.write('static const uint16_t URA_FACE[384 * 384] = {\n')
    flat = [rgb565(c) for c in face.reshape(-1, 3)]
    for i in range(0, len(flat), 24): f.write(','.join('0x%04X' % v for v in flat[i:i + 24]) + ',\n')
    f.write('};\n')

# the frame: the photo scaled so its glass fills the 384 square, the 48 px round it is the yellow frame and the shell
sx, sy = (306 - 128.5) / 384, (397 - 224) / 384
big = np.zeros((480, 480, 3), np.uint8)
for y in range(480):
    for x in range(480):
        px = min(max(128.5 + (x - 48 + 0.5) * sx, 0), 558); py = min(max(224 + (y - 48 + 0.5) * sy, 0), 558)
        big[y, x] = np.clip(sample(px, py), 0, 255)
def strip(a): return b''.join(struct.pack('<H', rgb565(c)) for c in a.reshape(-1, 3))
with open(os.path.join(out, 'Uratama.bdr'), 'wb') as f:
    f.write(b'TBDR' + struct.pack('<HH', 480, 48))
    f.write(strip(big[0:48, :])); f.write(strip(big[432:480, :])); f.write(strip(big[48:432, 0:48])); f.write(strip(big[48:432, 432:480]))
prev = big.copy(); prev[48:432, 48:432] = face
Image.fromarray(prev).save(os.path.join(out, 'face_preview.png'))
