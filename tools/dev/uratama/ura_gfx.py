"""Uratama text/picture format (found 13 December): a half screen is 15 dots tall, stored as columns of 2 bytes.
Top half (rows 0-14): columns right to left; byte 0 = rows 6..0 (bit 0 = row 6, bit 7 unused), byte 1 = rows 14..7 (bit 0 = row 14).
Bottom half (rows 15-29): columns left to right; byte 0 = rows 23..29 (bit 0 = row 23), byte 1 = rows 15..22 (bit 0 = row 15).
A full screen (routine D4DC) is 128 bytes: 64 for the top half, then 64 for the bottom. Strips (D61A) are N columns of 2 bytes."""
from PIL import Image
def col_dots(b0, b1):
    """the 15 dots of one column, top to bottom, in the top half's byte order"""
    return [(b0 >> (6 - r)) & 1 for r in range(7)] + [(b1 >> (7 - r)) & 1 for r in range(8)]
def strip(data, cols):
    """a strip in top-half order (reads left to right as the bytes go, the screen reverses it): 15 x cols image"""
    im = Image.new('1', (cols, 15), 1)
    for c in range(cols):
        if 2 * c + 1 >= len(data): break
        d = col_dots(data[2 * c], data[2 * c + 1])
        for r in range(15):
            if d[r]: im.putpixel((c, r), 0)
    return im
def full_screen(data):
    im = Image.new('1', (32, 30), 1)
    for c in range(32):          # top: column 31 - c
        d = col_dots(data[2 * c], data[2 * c + 1])
        for r in range(15):
            if d[r]: im.putpixel((31 - c, r), 0)
    for c in range(32):          # bottom: column c; byte0 rows 23..29, byte1 rows 15..22
        b0, b1 = data[64 + 2 * c], data[65 + 2 * c]
        for k in range(7):
            if (b0 >> k) & 1: im.putpixel((c, 23 + k), 0)
        for k in range(8):
            if (b1 >> k) & 1: im.putpixel((c, 15 + k), 0)
    return im
def encode_full(im):
    out = bytearray(128)
    px = lambda x, y: 1 if im.getpixel((x, y)) in (0, (0, 0, 0)) else 0
    for c in range(32):
        x = 31 - c
        out[2 * c] = sum(px(x, 6 - k) << k for k in range(7))
        out[2 * c + 1] = sum(px(x, 14 - k) << k for k in range(8))
        out[64 + 2 * c] = sum(px(c, 23 + k) << k for k in range(7))
        out[65 + 2 * c] = sum(px(c, 15 + k) << k for k in range(8))
    return bytes(out)
