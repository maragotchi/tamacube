/* GeneralPlus GPL162xx-style PPU (tile pages + sprites), ported from MAME's gpl_renderer.cpp / generalplus_gpl162xx_soc_video.cpp
 * (BSD-3-Clause, Ryan Holtz / David Haywood). It renders from the harness' video registers: RAM() (0x7000..0x77ff), the palette RAM
 * and the two sprite RAM banks, reading tile/sprite graphics through gfx_read() (the CPU address space; flash is mapped at 0x9000).
 * Included by smart_pc.c; it needs: RAM(0x10000), gfx_read(addr) and the palram / spram arrays defined there. */
#ifndef SMART_PPU_H
#define SMART_PPU_H
#include <stdint.h>
#include "smart_ram.h"
#include <string.h>

extern uint16_t palram[1024];
extern uint16_t spram[0x800];
static uint16_t gfx_read(uint32_t a);
static size_t flash_words;                        /* (both are defined in smart_pc.h) */

/* What a render reads: the live picture registers, palette and sprites, or the copy taken at the end of a game frame (sm_picture565_snap).
 * The game rewrites sprites and then their palettes at the start of a frame; a picture drawn in between got black sprites (black lines on
 * the board, where the display task draws on the other core while the game runs). */
#define PPU_SNAP_REGS 0x200u                     /* 0x7000..0x71ff: the picture registers and the row scroll table */
static const uint16_t *ppu_regs;                  /* NULL: the live registers in RAM */
static const uint16_t *ppu_pal = palram, *ppu_spr = spram;
#define VR(a) (ppu_regs ? ppu_regs[(a) - 0x7000u] : RAM((a)))
static uint16_t ppu_linebuf[640];

/* The LCD's 128 x 128 pixels in the 320 x 240 canvas: from column 96 and from row 1. The game's backgrounds leave the canvas' row 0 black and
 * fill rows 1 to 128, on every screen (24 December 2026: until then the panel had a black line at the top and lacked the picture's last row). */
#define PPU_WIN 128
#define PPU_WIN_X 96
#define PPU_WIN_Y 1

static inline uint8_t ppu_mix(uint8_t bottom, uint8_t top, uint8_t alpha) { return (uint8_t)(((0x20 - alpha) * bottom + alpha * top) >> 5); }

static void ppu_tilestrip(uint32_t screenwidth, uint32_t drawwidthmask, int blend, int flip_x, uint32_t tile_h, uint32_t tile_w, uint32_t gfxaddr, uint32_t tile,
                          uint32_t tile_scanline, int drawx, int flip_y, uint32_t palette_offset, uint32_t nc_bpp, uint32_t bits_per_row, uint32_t words_per_tile, uint8_t blendlevel)
{
    uint32_t yflipmask = flip_y ? tile_h - 1 : 0;
    uint32_t m = gfxaddr + words_per_tile * tile + bits_per_row * (tile_scanline ^ yflipmask);
    uint32_t bits = 0, nbits = 0;
    for (int32_t x = flip_x ? (int32_t)tile_w - 1 : 0; flip_x ? x >= 0 : x < (int32_t)tile_w; flip_x ? x-- : x++) {
        int realdrawpos = (drawx + x) & drawwidthmask;
        bits <<= nc_bpp;
        if (nbits < nc_bpp) {
            uint16_t b = gfx_read(m++ & 0x7ffffff);
            b = (uint16_t)((b << 8) | (b >> 8));
            bits |= (uint32_t)b << (nc_bpp - nbits);
            nbits += 16;
        }
        nbits -= nc_bpp;
        uint32_t pal = palette_offset + (bits >> 16);
        bits &= 0xffff;
        if (realdrawpos >= 0 && realdrawpos < (int)screenwidth) {
            uint16_t rgb = ppu_pal[pal & 0x3ff];
            if (!(rgb & 0x8000)) {
                if (blend && !(ppu_linebuf[realdrawpos] & 0x8000)) {
                    uint16_t o = ppu_linebuf[realdrawpos];
                    ppu_linebuf[realdrawpos] = (uint16_t)((ppu_mix((o >> 10) & 0x1f, (rgb >> 10) & 0x1f, blendlevel) << 10) | (ppu_mix((o >> 5) & 0x1f, (rgb >> 5) & 0x1f, blendlevel) << 5) | ppu_mix(o & 0x1f, rgb & 0x1f, blendlevel));
                } else ppu_linebuf[realdrawpos] = rgb;
            }
        }
    }
}

static void ppu_draw_sprite(uint32_t palbank, int highres, uint32_t scanline, int priority, uint32_t spritegfx, uint32_t base_addr)
{
    uint32_t tile = ppu_spr[base_addr + 0];
    int16_t x = (int16_t)ppu_spr[base_addr + 1], y = (int16_t)ppu_spr[base_addr + 2];
    uint16_t attr = ppu_spr[base_addr + 3];
    if (!tile) return;
    if (((attr & 0x3000) >> 12) != (uint32_t)priority) return;
    uint32_t screenwidth = 320, screenheight = 256, xmask = 0x1ff, ymask = 0x1ff;
    if (highres) { screenwidth = 640; screenheight = 512; xmask = 0x3ff; ymask = 0x3ff; }
    uint32_t tile_h = 8u << ((attr & 0x00c0) >> 6), tile_w = 8u << ((attr & 0x0030) >> 4);
    if (!(VR(0x7042) & 0x0002)) { x = (int16_t)(((screenwidth / 2) + x) - tile_w / 2); y = (int16_t)(((screenheight / 2) - y) - (tile_h / 2)); }
    x &= xmask; y &= ymask;
    int firstline = y, lastline = (y + (int)(tile_h - 1)) & ymask;
    int blend = (attr & 0x4000) != 0, flip_x = (attr & 0x0004) != 0, flip_y = (attr & 0x0008) != 0;
    uint32_t bpp = attr & 3, nc_bpp = (bpp + 1) << 1, bits_per_row = nc_bpp * tile_w / 16;
    static const uint8_t lv[4] = { 0x08, 0x10, 0x18, 0x20 };
    uint8_t blendlevel = lv[VR(0x702a) & 3];
    uint32_t words_per_tile = bits_per_row * tile_h;
    tile |= (uint32_t)(ppu_spr[(base_addr / 4) + 0x400] & 0x00ff) << 16;           /* regular extended mode: one extra word per sprite in bank 1 */
    blendlevel = (uint8_t)(((ppu_spr[(base_addr / 4) + 0x400] & 0x3f00) >> 8) >> 1);
    if (VR(0x7042) & 0x0010) words_per_tile = 8; else tile &= 0xffff;           /* direct addressing mode */
    uint32_t palette_offset = (attr & 0x0f00) >> 4;
    if (palbank & 1) palette_offset |= 0x100;
    if (attr & 0x8000) palette_offset |= 0x200;
    palette_offset >>= nc_bpp; palette_offset <<= nc_bpp;
    if (firstline < lastline) {
        int scanx = (int)scanline - firstline;
        if (scanx >= 0 && (int)scanline <= lastline) ppu_tilestrip(screenwidth, xmask, blend, flip_x, tile_h, tile_w, spritegfx, tile, scanx, x, flip_y, palette_offset, nc_bpp, bits_per_row, words_per_tile, blendlevel);
    } else {
        int tf = firstline - (int)(screenheight << 1), tl = lastline, scanx = (int)scanline - tf;
        if (scanx >= 0 && (int)scanline <= tl) ppu_tilestrip(screenwidth, xmask, blend, flip_x, tile_h, tile_w, spritegfx, tile, scanx, x, flip_y, palette_offset, nc_bpp, bits_per_row, words_per_tile, blendlevel);
        tf = firstline; tl = lastline + (int)(screenheight << 1); scanx = (int)scanline - tf;
        if (scanx >= 0 && (int)scanline <= tl) ppu_tilestrip(screenwidth, xmask, blend, flip_x, tile_h, tile_w, spritegfx, tile, scanx, x, flip_y, palette_offset, nc_bpp, bits_per_row, words_per_tile, blendlevel);
    }
}

static void ppu_draw_sprites(uint32_t palbank, int highres, uint32_t scanline, int priority, uint32_t spritegfx)
{
    if (!(VR(0x7042) & 0x0001)) return;
    int sprlimit = (VR(0x7042) & 0xff00) >> 8; if (sprlimit == 0) sprlimit = 0x100;
    for (int n = 0; n < sprlimit; n++) ppu_draw_sprite(palbank, highres, scanline, priority, spritegfx, 4u * n);
}

static void ppu_draw_page(uint32_t palbank, uint32_t scanline, int priority, uint16_t gfx_msb, uint16_t gfx_lsb, const uint16_t *scroll, const uint16_t *regs, uint32_t which)
{
    uint32_t attr = regs[0], ctrl = regs[1];
    if (!(ctrl & 0x0008)) return;
    if (((attr & 0x3000) >> 12) != (uint32_t)priority) return;
    uint32_t gfxfull = (VR(0x707f) & 0x0040) ? (((uint32_t)(gfx_msb & 0x07ff) << 16) | gfx_lsb) : (uint32_t)gfx_lsb * 0x40;
    if (ctrl & 0x0001) {                                                         /* bitmap / line map mode */
        uint32_t tilemap = regs[2], palette_map = regs[3], yscroll = scroll[1];
        if (!tilemap && (ctrl & 0x80)) {                                         /* no line table: a 128 x 128 RGB565 picture in the LCD window. The camera's photos are
                                                                                    stored like this (read back from the LCD panel) and the album shows them so */
            if (scanline - PPU_WIN_Y < PPU_WIN) { uint32_t src = gfxfull + (scanline - PPU_WIN_Y) * PPU_WIN; for (int i = 0; i < PPU_WIN; i++) { uint16_t d = gfx_read(src + i); ppu_linebuf[PPU_WIN_X + i] = (uint16_t)(((d >> 11) << 10) | (((d >> 6) & 31) << 5) | (d & 31)); } }
            return;
        }
        uint32_t realline = (scanline + yscroll) & 0xff;
        uint32_t tile = gfx_read(tilemap + realline);
        uint16_t palette = gfx_read(palette_map + realline / 2);
        if (scanline & 1) palette >>= 8; else palette &= 0x00ff;
        uint32_t sourcebase = tile | ((uint32_t)palette << 16); sourcebase += gfxfull;
        if (ctrl & 0x80) { for (int i = 0; i < 320; i++) { uint16_t d = gfx_read(sourcebase + i); if (!(d & 0x8000)) ppu_linebuf[i] = d & 0x7fff; } }
        else {
            uint32_t bpp = attr & 3, nc_bpp = (bpp + 1) << 1, palette_offset = (attr & 0x0f00) >> 4;
            palette_offset >>= nc_bpp; palette_offset <<= nc_bpp;
            uint32_t bits = 0, nbits = 0;
            for (int i = 0; i < 320; i++) {
                bits <<= nc_bpp;
                if (nbits < nc_bpp) { uint16_t b = gfx_read(sourcebase++ & 0x3fffff); b = (uint16_t)((b << 8) | (b >> 8)); bits |= (uint32_t)b << (nc_bpp - nbits); nbits += 16; }
                nbits -= nc_bpp;
                uint32_t pal = palette_offset + (bits >> 16); bits &= 0xffff;
                uint16_t rgb = ppu_pal[pal & 0x3ff]; if (!(rgb & 0x8000)) ppu_linebuf[i] = rgb;
            }
        }
        return;
    }
    uint32_t logical_scanline = scanline, total_width, y_mask, screenwidth;
    if (attr & 0x8000) { total_width = 1024; y_mask = 0x200; screenwidth = 640; } else { total_width = 512; y_mask = 0x100; screenwidth = 320; }
    if (attr & 0x4000) y_mask <<= 1;
    uint32_t drawwidthmask = total_width - 1; y_mask--;
    uint32_t xscroll = scroll[0], yscroll = scroll[1], tilemap_rambase = regs[2], exattr_rambase = regs[3];
    int tile_width = (attr & 0x0030) >> 4;
    uint32_t tile_h = 8u << ((attr & 0x00c0) >> 6), tile_w = 8u << tile_width, tile_count_x = total_width / tile_w;
    uint32_t bitmap_y = (logical_scanline + yscroll) & y_mask, y0 = bitmap_y / tile_h, tile_scanline = bitmap_y % tile_h;
    uint32_t bpp = attr & 3, nc_bpp = (bpp + 1) << 1, bits_per_row = nc_bpp * tile_w / 16;
    int row_scroll = (ctrl & 0x0010) != 0;
    static const uint8_t lv[4] = { 0x08, 0x10, 0x18, 0x20 };
    uint8_t blendlevel = lv[VR(0x702a) & 3];
    uint32_t words_per_tile = (VR(0x707f) & 0x0004) ? 8 : bits_per_row * tile_h;
    int realxscroll = (int)xscroll;
    if (row_scroll) realxscroll += (int16_t)VR(0x7100 + (logical_scanline & 0xff));
    int upperscrollbits = realxscroll >> (tile_width + 3), endpos = (int)((screenwidth + tile_w) / tile_w);
    (void)which;
    for (int x0 = 0; x0 < endpos; x0++) {
        int realx0 = (x0 + upperscrollbits) & (int)(tile_count_x - 1);
        uint32_t tile_address = realx0 + (tile_count_x * y0);
        uint32_t tile = (ctrl & 0x0004) ? gfx_read(tilemap_rambase) : gfx_read(tilemap_rambase + tile_address);
        if (!tile && (VR(0x707f) & 0x0002)) continue;
        uint32_t tileattr = attr, tilectrl = ctrl;
        if (VR(0x707f) & 0x0004) {
            uint16_t ex = (tilectrl & 0x0004) ? gfx_read(exattr_rambase) : gfx_read(exattr_rambase + tile_address / 2);
            if (realx0 & 1) ex >>= 8; else ex &= 0x00ff;
            tile |= (uint32_t)(ex & 0xff) << 16;
        } else if ((tilectrl & 2) == 0) {
            uint16_t ex = (tilectrl & 0x0004) ? gfx_read(exattr_rambase) : gfx_read(exattr_rambase + tile_address / 2);
            if (realx0 & 1) ex >>= 8; else ex &= 0x00ff;
            tileattr &= ~0x000cu; tileattr |= (ex >> 2) & 0x000c;
            tileattr &= ~0x0f00u; tileattr |= (ex << 8) & 0x0f00;
            tilectrl &= ~0x0100u; tilectrl |= (ex << 2) & 0x0100;
        }
        int blend = (tilectrl & 0x0100) != 0, flip_x = (tileattr & 4) != 0, flip_y = (tileattr & 8) != 0;
        uint32_t palette_offset = (tileattr & 0x0f00) >> 4;
        if (gfx_msb & 0x8000) palette_offset |= 0x200;
        palette_offset >>= nc_bpp; palette_offset <<= nc_bpp;
        int drawx = (int)(x0 * tile_w) - (realxscroll & (int)(tile_w - 1));
        ppu_tilestrip(screenwidth, drawwidthmask, blend, flip_x, tile_h, tile_w, gfxfull, tile, tile_scanline, drawx, flip_y, palette_offset, nc_bpp, bits_per_row, words_per_tile, blendlevel);
    }
}

/* render the 320x240 picture into rgb888 (w*h*3 bytes) */
static void ppu_render(uint8_t *rgb, int W, int H)
{
    uint32_t palbank = VR(0x703a);
    uint16_t spr_lsb = VR(0x7022), spr_msb = VR(0x702d);
    uint32_t spritegfx = (VR(0x707f) & 0x0040) ? (((uint32_t)(spr_msb & 0x07ff) << 16) | spr_lsb) : (uint32_t)spr_lsb * 0x40;
    uint16_t sc[4][2] = { { VR(0x7010), VR(0x7011) }, { VR(0x7016), VR(0x7017) }, { VR(0x7000), VR(0x7001) }, { VR(0x7008), VR(0x7009) } };
    uint16_t rg[4][4] = { { VR(0x7012), VR(0x7013), VR(0x7014), VR(0x7015) }, { VR(0x7018), VR(0x7019), VR(0x701a), VR(0x701b) }, { VR(0x7004), VR(0x7005), VR(0x7006), VR(0x7007) }, { VR(0x700c), VR(0x700d), VR(0x700e), VR(0x700f) } };
    uint16_t gl[4] = { VR(0x7020), VR(0x7021), VR(0x7023), VR(0x7024) }, gm[4] = { VR(0x702b), VR(0x702c), VR(0x702e), VR(0x702f) };
    for (int line = 0; line < H; line++) {
        for (int x = 0; x < 640; x++) ppu_linebuf[x] = 0;
        for (int p = 0; p < 4; p++) {
            for (int t = 0; t < 4; t++) ppu_draw_page(palbank, (uint32_t)line, p, gm[t], gl[t], sc[t], rg[t], (uint32_t)t);
            ppu_draw_sprites(palbank, 0, (uint32_t)line, p, spritegfx);
        }
        for (int x = 0; x < W; x++) {
            uint16_t px = (ppu_linebuf[x] & 0x8000) ? 0 : ppu_linebuf[x];
            uint8_t *o = rgb + ((size_t)line * W + x) * 3;
            o[0] = (uint8_t)(((px >> 10) & 31) << 3 | ((px >> 10) & 31) >> 2); o[1] = (uint8_t)(((px >> 5) & 31) << 3 | ((px >> 5) & 31) >> 2); o[2] = (uint8_t)((px & 31) << 3 | (px & 31) >> 2);
        }
    }
}

/* ---- the LCD window, for the panel ----
 * The Smart's panel shows 128 x 128 pixels of the 320 x 240 canvas. This draws what ppu_render() above does, but only that window: the sprites are sorted out once a
 * picture instead of once a line, a tile's row is read from where it lies, and nothing outside the window is touched. The two must agree on every pixel
 * (tools/smart/bench/t_picture.py). */
typedef struct { uint32_t gfx; int16_t x, y; uint16_t pal; int8_t level; uint8_t w, h, nc, row_words, flip_x, flip_y; } PpuSprite;      /* x: in the window, y: on the canvas; level: how much it covers what is under it (32nds), -1 = wholly */
typedef struct { uint32_t attr, ctrl, gfx, map, ex, xs, ys; uint16_t msb; } PpuPage;
static PpuSprite *ppu_sprites;

static const uint16_t *ppu_words(uint32_t a, uint32_t n, uint32_t mask, uint16_t *copy)       /* n words of graphics: in place if they lie together, or else a copy (the address goes round at the mask) */
{
    a &= mask;
    if (a + n <= mask) {
#ifdef FL_PTR
        if (a >= 0x9000) { const uint32_t w = a - 0x9000; if (w + n <= flash_words && (w & 2047) + n <= 2048) return FL_PTR(w); }
#endif
        if (a + n <= 0x2800 || (a >= 0x2800 && a + n <= 0x9000)) return RAMP(a);
    }
    for (uint32_t i = 0; i < n; i++) copy[i] = gfx_read((a + i) & mask);
    return copy;
}
static inline uint32_t ppu_over(uint32_t under, uint32_t over, uint32_t level)     /* the three colours at once, each with room for the product above it */
{
    under = (under | under << 16) & 0x03e07c1f; over = (over | over << 16) & 0x03e07c1f;
    under = (under * (32 - level) + over * level) >> 5 & 0x03e07c1f;
    return (under | under >> 16) & 0x7fff;
}
static inline __attribute__((always_inline)) void ppu_pixels(uint16_t *d, int step, const uint8_t *s, uint32_t k, int n, const uint16_t *pal, const int nc, const int blend, uint32_t level)
{
    for (; n > 0; n--, k++, d += step) {
        uint32_t i;
        if (nc == 8) i = s[k];
        else if (nc == 4) i = (k & 1) ? s[k >> 1] & 15u : s[k >> 1] >> 4;
        else if (nc == 2) i = s[k >> 2] >> (6 - 2 * (k & 3)) & 3u;
        else { const uint32_t b = 6 * k, o = b & 7; i = ((uint32_t)s[b >> 3] << 8 | (o > 2 ? s[(b >> 3) + 1] : 0)) >> (10 - o) & 63u; }
        const uint32_t c = pal[i];
        if (!(c & 0x8000)) *d = (uint16_t)(blend ? ppu_over(*d, c, level) : c);
    }
}
/* a row of w pixels whose left edge is at x of the window, from the words at a */
static void ppu_row(uint16_t *line, int x, uint32_t a, uint32_t mask, int w, int nc, int flip_x, const uint16_t *pal, int level)
{
    const int from = x < 0 ? -x : 0, to = x + w > PPU_WIN ? PPU_WIN - x : w;       /* the part of it in the window */
    if (from >= to) return;
    uint16_t copy[8 * PPU_WIN / 16];
    const uint8_t *s = (const uint8_t *)ppu_words(a, (uint32_t)(nc * w) / 16, mask, copy);
    uint16_t *d = line + x + (flip_x ? to - 1 : from); const int step = flip_x ? -1 : 1, n = to - from; const uint32_t k = (uint32_t)(flip_x ? w - to : from), v = (uint32_t)level;
    if (level < 0) switch (nc) { case 2: ppu_pixels(d, step, s, k, n, pal, 2, 0, 0); break; case 4: ppu_pixels(d, step, s, k, n, pal, 4, 0, 0); break; case 6: ppu_pixels(d, step, s, k, n, pal, 6, 0, 0); break; default: ppu_pixels(d, step, s, k, n, pal, 8, 0, 0); }
    else switch (nc) { case 2: ppu_pixels(d, step, s, k, n, pal, 2, 1, v); break; case 4: ppu_pixels(d, step, s, k, n, pal, 4, 1, v); break; case 6: ppu_pixels(d, step, s, k, n, pal, 6, 1, v); break; default: ppu_pixels(d, step, s, k, n, pal, 8, 1, v); }
}
static const uint16_t *ppu_palette(uint32_t offset, int nc) { return ppu_pal + (offset >> nc << nc); }

/* the sprites that show in the window, by priority: ends[p] is where those of priority p end */
static void ppu_sort_sprites(int ends[4])
{
    const uint32_t mode = VR(0x7042), palbank = VR(0x703a), msb = VR(0x702d), lsb = VR(0x7022);
    const uint32_t gfx = (VR(0x707f) & 0x0040) ? ((msb & 0x07ff) << 16 | lsb) : lsb * 0x40;
    int n = 0, limit = (int)(mode >> 8 & 0xff); if (!limit) limit = 0x100;
    if (!(mode & 1) || !ppu_sprites) limit = 0;
    for (uint32_t p = 0; p < 4; p++) {
        for (int i = 0; i < limit; i++) {
            const uint16_t *e = ppu_spr + 4 * i; uint32_t tile = e[0]; const uint32_t attr = e[3];
            if (!tile || (attr >> 12 & 3) != p) continue;
            const int h = 8 << (attr >> 6 & 3), w = 8 << (attr >> 4 & 3), nc = (int)((attr & 3) + 1) * 2;
            int x = (int16_t)e[1], y = (int16_t)e[2];
            if (!(mode & 2)) { x = (int16_t)(160 + x - w / 2); y = (int16_t)(128 - y - h / 2); }                  /* from the middle of the canvas */
            x &= 0x1ff; y &= 0x1ff; if (y + h > 0x200) y -= 0x200;                                                  /* (a sprite that goes round the right edge shows at most 63 pixels on the left: not in the window) */
            if (y >= PPU_WIN_Y + PPU_WIN || y + h <= PPU_WIN_Y || x >= PPU_WIN_X + PPU_WIN || x + w <= PPU_WIN_X || x + w > 0x200) continue;
            const uint32_t more = ppu_spr[0x400 + i], row_words = (uint32_t)(nc * w) / 16;
            uint32_t words = row_words * (uint32_t)h;
            if (mode & 0x10) { words = 8; tile |= (more & 0xff) << 16; }                                            /* direct addressing */
            PpuSprite *o = &ppu_sprites[n++];
            o->gfx = gfx + words * tile; o->x = (int16_t)(x - PPU_WIN_X); o->y = (int16_t)y; o->w = (uint8_t)w; o->h = (uint8_t)h; o->nc = (uint8_t)nc; o->row_words = (uint8_t)row_words;
            o->flip_x = (attr & 4) != 0; o->flip_y = (attr & 8) != 0; o->level = (int8_t)((attr & 0x4000) ? (more & 0x3f00) >> 9 : -1);
            o->pal = (uint16_t)(ppu_palette((attr & 0x0f00) >> 4 | (palbank & 1) << 8 | (attr & 0x8000 ? 0x200 : 0), nc) - ppu_pal);
        }
        ends[p] = n;
    }
}
static void ppu_page_line(uint16_t *line, const PpuPage *g, uint32_t y)         /* y: the canvas' row */
{
    static const uint8_t lv[4] = { 0x08, 0x10, 0x18, 0x20 };
    const uint32_t attr = g->attr, ctrl = g->ctrl; const int nc = (int)((attr & 3) + 1) * 2; uint16_t copy[PPU_WIN];
    if (ctrl & 0x0001) {                                                         /* bitmap / line map mode */
        if (!g->map && (ctrl & 0x80)) {                                          /* no line table: a 128 x 128 RGB565 picture in the LCD window (the camera's photos: see ppu_draw_page) */
            const uint16_t *s = ppu_words(g->gfx + (y - PPU_WIN_Y) * PPU_WIN, PPU_WIN, 0x7ffffff, copy);
            for (int i = 0; i < PPU_WIN; i++) { const uint32_t d = s[i]; line[i] = (uint16_t)((d >> 11) << 10 | (d >> 6 & 31) << 5 | (d & 31)); }
            return;
        }
        const uint32_t real = (y + g->ys) & 0xff; uint32_t bank = gfx_read(g->ex + real / 2); bank = (y & 1) ? bank >> 8 : bank & 0xff;
        const uint32_t from = (gfx_read(g->map + real) | bank << 16) + g->gfx;
        if (ctrl & 0x80) { const uint16_t *s = ppu_words(from + PPU_WIN_X, PPU_WIN, 0x7ffffff, copy); for (int i = 0; i < PPU_WIN; i++) if (!(s[i] & 0x8000)) line[i] = s[i]; }
        else ppu_row(line, 0, from + (uint32_t)(PPU_WIN_X * nc) / 16, 0x3fffff, PPU_WIN, nc, 0, ppu_palette((attr & 0x0f00) >> 4, nc), -1);
        return;
    }
    const uint32_t across = (attr & 0x8000) ? 1024 : 512, down = ((attr & 0x8000) ? 0x200u : 0x100u) << ((attr & 0x4000) ? 1 : 0), mode = VR(0x707f);
    const int wide = (int)(attr >> 4 & 3) + 3, w = 1 << wide, h = 8 << (attr >> 6 & 3), columns = (int)across >> wide;
    const uint32_t yy = (y + g->ys) & (down - 1), row_words = (uint32_t)(nc * w) / 16, words = (mode & 4) ? 8 : row_words * (uint32_t)h, ty = yy & (uint32_t)(h - 1), at = (uint32_t)columns * (yy / (uint32_t)h);
    int scroll = (int)g->xs; if (ctrl & 0x0010) scroll += (int16_t)VR(0x7100 + (y & 0xff));
    const int fine = scroll & (w - 1), coarse = scroll >> wide, level = lv[VR(0x702a) & 3];
    for (int c = (PPU_WIN_X + fine) >> wide; (c << wide) - fine < PPU_WIN_X + PPU_WIN; c++) {
        const uint32_t cell = at + (uint32_t)((c + coarse) & (columns - 1)); uint32_t tile = gfx_read((ctrl & 4) ? g->map : g->map + cell), a = attr, blend = ctrl & 0x0100;
        if (!tile && (mode & 2)) continue;
        if ((mode & 4) || !(ctrl & 2)) {
            uint32_t ex = gfx_read((ctrl & 4) ? g->ex : g->ex + cell / 2); ex = (cell & 1) ? ex >> 8 : ex & 0xff;
            if (mode & 4) tile |= ex << 16; else { a = (attr & ~0x0f0cu) | (ex >> 2 & 0x000c) | (ex << 8 & 0x0f00); blend = ex << 2 & 0x0100; }
        }
        ppu_row(line, (c << wide) - fine - PPU_WIN_X, g->gfx + words * tile + row_words * ((a & 8) ? (uint32_t)h - 1 - ty : ty), 0x7ffffff, w, nc, (a & 4) != 0,
                ppu_palette((a & 0x0f00) >> 4 | (g->msb & 0x8000 ? 0x200 : 0), nc), blend ? level : -1);
    }
}
/* the window as RGB565, 128 x 128 */
static void ppu_render_win(uint16_t *out)
{
    static const uint8_t scroll[4] = { 0x10, 0x16, 0x00, 0x08 }, regs[4] = { 0x12, 0x18, 0x04, 0x0c }, lsb[4] = { 0x20, 0x21, 0x23, 0x24 }, msb[4] = { 0x2b, 0x2c, 0x2e, 0x2f };
    if (!ppu_sprites) ppu_sprites = (PpuSprite *)SM_ALLOC(0x100 * sizeof(PpuSprite));
    PpuPage page[4]; int ends[4];
    for (int t = 0; t < 4; t++) {
        PpuPage *g = &page[t]; const uint32_t r = 0x7000u + regs[t], l = VR(0x7000 + lsb[t]);
        g->attr = VR(r); g->ctrl = VR(r + 1); g->map = VR(r + 2); g->ex = VR(r + 3); g->xs = VR(0x7000 + scroll[t]); g->ys = VR(0x7001 + scroll[t]); g->msb = VR(0x7000 + msb[t]);
        g->gfx = (VR(0x707f) & 0x0040) ? ((uint32_t)(g->msb & 0x07ff) << 16 | l) : l * 0x40;
    }
    ppu_sort_sprites(ends);
    for (int y = PPU_WIN_Y; y < PPU_WIN_Y + PPU_WIN; y++) {
        uint16_t line[PPU_WIN]; memset(line, 0, sizeof line);
        for (int p = 0, i = 0; p < 4; p++) {
            for (int t = 0; t < 4; t++) if ((page[t].ctrl & 8) && (page[t].attr >> 12 & 3) == (uint32_t)p) ppu_page_line(line, &page[t], (uint32_t)y);
            for (; i < ends[p]; i++) {
                const PpuSprite *e = &ppu_sprites[i]; int row = y - e->y;
                if (row < 0 || row >= e->h) continue;
                if (e->flip_y) row = e->h - 1 - row;
                ppu_row(line, e->x, e->gfx + (uint32_t)row * e->row_words, 0x7ffffff, e->w, e->nc, e->flip_x, ppu_pal + e->pal, e->level);
            }
        }
        for (int x = 0; x < PPU_WIN; x++) { const uint32_t c = line[x]; *out++ = (uint16_t)((c & 0x7fe0) << 1 | (c >> 4 & 0x20) | (c & 0x1f)); }
    }
}
#endif
