#!/usr/bin/env python3
"""Makes the menus' fonts for the Touch-LCD-1.54 (firmware/libraries/TamaBoard/src/board_ui_fonts_lcd154.h).

Its menus are laid out for 480 x 480 like the 2.16's and halved on the way to the 240 x 240 LCD. The 2.16's letters halved are blurry: their
strokes end up between two LCD pixels. These are the same three (Segoe UI, its Semibold for the rows and its Bold for the titles) made at the
LCD's own size, and a quarter larger, as its menus fill the whole screen (ui.cpp). FreeType's version 40 hinting fits them to whole pixels in
height only: smooth, with the letters' own shapes and spacing (version 35 fits the width too: crisper, but uneven gaps and a different look;
the owner chose this one, 16 December). ui.cpp draws each of their pixels as a block of 2 x 2, which the halving turns back into one pixel.

    python tools/ui_font_lcd154.py

A character the font does not have is the 2.16's, halved. Needs Pillow and Windows' Segoe UI.
"""
import os
import re

os.environ["FREETYPE_PROPERTIES"] = "truetype:interpreter-version=40"  # read when Pillow loads FreeType: before the import
from PIL import Image, ImageDraw, ImageFont  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "firmware", "tama", "src", "ui", "ui_fonts.h")
OUT = os.path.join(ROOT, "firmware", "libraries", "TamaBoard", "src", "board_ui_fonts_lcd154.h")
FONTS = {"S": ("segoeui.ttf", 11), "B": ("seguisb.ttf", 15), "H": ("segoeuib.ttf", 20)}
GLYPH = re.compile(r"\{(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+),(-?\d+)\}")
SIDE, PEN, BASE = 64, 16, 32  # the picture a character is drawn in, and where


def halved(bits, off, w, h, xo, yo):
    big = Image.new("L", (SIDE * 2, SIDE * 2), 0)
    for y in range(h):
        for x in range(w):
            v = bits[off + y * ((w + 1) // 2) + x // 2]
            big.putpixel((PEN * 2 + xo + x, BASE * 2 + yo + y), (v >> 4 if x & 1 else v & 15) * 17)
    return big.resize((SIDE, SIDE), Image.BOX)


def main():
    text = open(SOURCE, encoding="utf-8").read()
    out = ["// The menus' fonts for the Touch-LCD-1.54, made by tools/ui_font_lcd154.py at the LCD's own size (the same characters and layout",
           "// as ui_fonts.h; line heights and advances in LCD pixels, two of the menus' each).",
           "#pragma once", re.search(r"typedef struct \{ uint32_t cp;.*?UiGlyph;", text).group(0),
           re.search(r"typedef struct \{ const UiGlyph.*?UiFont;", text).group(0)]
    for name, (file, px) in FONTS.items():
        old_bits = [int(v) for v in re.search(r"uif_%s_bits\[\] PROGMEM = \{(.*?)\};" % name, text, re.S).group(1).split(",") if v.strip()]
        old = [tuple(map(int, m.groups())) for m in GLYPH.finditer(re.search(r"uif_%s_g\[\] PROGMEM = \{(.*?)\};" % name, text, re.S).group(1))]
        line_height, ascent = map(int, re.search(r"uif_%s = \{uif_%s_g, \d+, uif_%s_bits, (\d+), (\d+)\};" % (name, name, name), text).groups())
        font = ImageFont.truetype(os.path.join(r"C:\Windows\Fonts", file), px)
        large = ImageFont.truetype(os.path.join(r"C:\Windows\Fonts", file), px * 64)  # its true widths
        missing = bytes(font.getmask(chr(0xFFFE)))
        bits, glyphs, kept = [], [], []
        for cp, off, w, h, xo, yo, adv in old:
            if cp > 0x7F and bytes(font.getmask(chr(cp))) == missing:
                image, advance = halved(old_bits, off, w, h, xo, yo), (adv + 1) // 2
                kept.append(hex(cp))
            else:
                image, advance = Image.new("L", (SIDE, SIDE), 0), int(large.getlength(chr(cp)) / 64 + 0.5)
                ImageDraw.Draw(image).text((PEN, BASE), chr(cp), font=font, fill=255, anchor="ls")
            level = image.point(lambda v: (v * 15 + 127) // 255)
            box = level.getbbox()
            if not box:
                glyphs.append((cp, len(bits), 0, 0, 0, 0, advance))
                continue
            x0, y0, x1, y1 = box
            glyphs.append((cp, len(bits), x1 - x0, y1 - y0, x0 - PEN, y0 - BASE, advance))
            for y in range(y0, y1):  # two pixels a byte, the left one in the low half
                for x in range(x0, x1, 2):
                    bits.append(level.getpixel((x, y)) | ((level.getpixel((x + 1, y)) if x + 1 < x1 else 0) << 4))
        out.append("static const uint8_t uif_%s_bits[] PROGMEM = {" % name)
        out += [",".join(map(str, bits[i:i + 32])) + "," for i in range(0, len(bits), 32)]
        out += ["};", "static const UiGlyph uif_%s_g[] PROGMEM = {" % name]
        out += ["{%d,%d,%d,%d,%d,%d,%d}," % g for g in glyphs]
        out += ["};", "static const UiFont uif_%s = {uif_%s_g, %d, uif_%s_bits, %d, %d};" %
                (name, name, len(glyphs), name, (line_height + 1) // 2, (ascent + 1) // 2)]
        print("uif_%s: %s at %d px, %d glyphs, %d bytes, halved from the 2.16's: %s" % (name, file, px, len(glyphs), len(bits), kept))
    with open(OUT, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
