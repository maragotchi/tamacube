/* Native drawing for the Tamagotchi m!x (S1C33L27, see l27.h). e->hle == 3.
 *
 * The m!x firmware copies its sprite compositor into RAM (0x55a-0xc23, the same code in all six versions; only the 18 data
 * addresses it was linked with differ) and spends 99% of its instructions there: for every screen pixel it walks the whole
 * sprite list. On the toy that keeps its 30 MHz CPU busy for most of a second per full redraw; interpreted on the board it
 * ran at 0.1-0.4x. Here the three routines that do it are done natively, from their entry:
 *   0x918, 0x990  compose rows y0..y1, columns x0..x1 into the 16-bit frame buffer at 0x8000 (128 wide)
 *   0xa98         the same, then the window to the panel and its pixels through the three colour tables (with a fog blend)
 * Each runs only if the RAM code is byte for byte the code below with its data addresses filled in (they are read out of it),
 * so other code at those addresses is interpreted as before. Results are those of the original, write for write; the time
 * the original takes passes as a stall (hle_charge), so the timer interrupts and the sound run through it as on the toy.
 * The cycle model is a sum over the paths the original takes, its costs fitted to the interpreter's own counts. */

enum {
    MIXF_COMPOSE, MIXF_CROW, MIXF_CPIX,                                  /* compose: calls, rows, pixels */
    MIXF_PCALL0, MIXF_SPR, MIXF_S_IMG0, MIXF_S_4000, MIXF_S_DYN, MIXF_S_DYH, MIXF_S_DXN, MIXF_S_DXW,
    MIXF_FB, MIXF_SAMPLE, MIXF_F40, MIXF_F20, MIXF_F10, MIXF_8BPP, MIXF_ODD, MIXF_EVEN, MIXF_SPECIAL,
    MIXF_CLEAR, MIXF_HIT, MIXF_MOD, MIXF_DIVSH, MIXF_DIVIT, MIXF_NONE, MIXF_ROMIMG,
    MIXF_LCD, MIXF_LCDOFF, MIXF_LROW, MIXF_LPIX, MIXF_LFOG, MIXF_LROWSKIP,
    MIXF_XCALL, MIXF_XROW, MIXF_XROWSKIP, MIXF_XPIX,                     /* a linked game's picture, straight to the panel (mixlink.h) */
    MIXF_N
};
/* cycles per path (fitted against the interpreter with the board's m!x timing; see the PC test harness mixrun) */
static const uint16_t mix_cost[MIXF_N] = {
    [MIXF_COMPOSE] = 329, [MIXF_CPIX] = 75,
    [MIXF_S_IMG0] = 24, [MIXF_S_4000] = 36, [MIXF_S_DYN] = 48, [MIXF_S_DYH] = 56, [MIXF_S_DXN] = 72, [MIXF_S_DXW] = 84,
    [MIXF_FB] = 99, [MIXF_F40] = 6, [MIXF_F20] = 7, [MIXF_F10] = 5, [MIXF_8BPP] = 197, [MIXF_ODD] = 224, [MIXF_EVEN] = 220,
    [MIXF_HIT] = 12, [MIXF_MOD] = 208, [MIXF_DIVIT] = 66, [MIXF_NONE] = 10,
    [MIXF_LCD] = 1773, [MIXF_LROW] = 31, [MIXF_LPIX] = 65, [MIXF_LFOG] = 128,
    /* mixlink.h, from 12 calls of a play date (the 20th and Gift, 28 December; one whole screen and five boxes of 837 pixels on each
     * side): with the costs of 0x710's own paths above, a call's total is 0.05% under the interpreter's for the screen and 0 to 0.4%
     * over for the boxes. The row's and the call's share are counted from their instructions; a row left out never came up. */
    [MIXF_XCALL] = 600, [MIXF_XROW] = 40, [MIXF_XROWSKIP] = 30, [MIXF_XPIX] = 104,
};
/* Fitted 2026-12-12 on 1,028 calls of all six versions (sprite flags also scrambled at random to reach every path): the
 * total matches the interpreter's cycles exactly, one call is off by 0.14% on average and 5% at most. MIXF_COMPOSE is the
 * cost of a call to 0x918 / 0x990 itself; inside 0xa98 that is part of MIXF_LCD. */

static const uint8_t mix_ref[0xc24 - 0x55a] = {
    0x77, 0xa5, 0x69, 0x30, 0x0e, 0xc0, 0x64, 0x2c, 0x01, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x05, 0x19, 0x88, 0xa5, 0x74, 0x2e, 0x87, 0x2e, 0x48, 0x2e,
    0x0e, 0xc0, 0x64, 0x2c, 0x00, 0xc0, 0x04, 0x72, 0x04, 0x68, 0x06, 0x18, 0x09, 0xc0, 0x64, 0x24, 0x84, 0x26, 0x14, 0x64, 0x48, 0xa5, 0x0e, 0xc0,
    0x64, 0x2c, 0x04, 0x71, 0x04, 0x68, 0x06, 0x18, 0x08, 0xc0, 0x64, 0x24, 0x74, 0x26, 0x14, 0x64, 0x47, 0xa5, 0x0e, 0xc0, 0x64, 0x28, 0x04, 0x68,
    0x0f, 0x0b, 0x95, 0x2e, 0x10, 0xc0, 0x64, 0x2c, 0x96, 0x24, 0x68, 0xaa, 0x26, 0xa4, 0x25, 0x60, 0x54, 0x22, 0x74, 0x22, 0x64, 0x22, 0x04, 0xc0,
    0x45, 0x24, 0x4a, 0x1f, 0x54, 0x2e, 0x74, 0x2e, 0x14, 0x70, 0x04, 0x68, 0x23, 0x18, 0x0e, 0xc0, 0x65, 0x2c, 0x54, 0x2e, 0x10, 0xc0, 0x04, 0x70,
    0x04, 0x68, 0x0b, 0x19, 0x08, 0x68, 0x09, 0x1b, 0x47, 0x68, 0x07, 0x11, 0x54, 0x2e, 0x20, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x34, 0x1b, 0x85, 0x2e,
    0x10, 0xc0, 0x64, 0x2c, 0x96, 0x24, 0x16, 0x88, 0x68, 0xaa, 0x26, 0xa4, 0x17, 0x88, 0x95, 0x2e, 0x25, 0x60, 0x54, 0x22, 0x74, 0x22, 0x64, 0x22,
    0x04, 0xc0, 0x44, 0x24, 0x45, 0x2e, 0x23, 0x1f, 0x45, 0x88, 0x0e, 0xc0, 0x65, 0x2c, 0x54, 0x2e, 0x10, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x0b, 0x19,
    0x08, 0x68, 0x09, 0x1b, 0x47, 0x68, 0x07, 0x11, 0x54, 0x2e, 0x20, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x12, 0x1b, 0x85, 0x2e, 0x10, 0xc0, 0x64, 0x2c,
    0x96, 0x24, 0x16, 0x88, 0x68, 0xaa, 0x26, 0xa4, 0x17, 0x88, 0x95, 0x2e, 0x25, 0x60, 0x54, 0x22, 0x74, 0x22, 0x64, 0x22, 0x04, 0xc0, 0x44, 0x24,
    0x45, 0x2e, 0xf5, 0x70, 0x54, 0x2e, 0x40, 0x06, 0x03, 0x02, 0x02, 0x84, 0x66, 0xa9, 0x06, 0x5c, 0x77, 0xa9, 0x17, 0x5c, 0x00, 0xc0, 0x04, 0x6c,
    0x44, 0x24, 0x14, 0x64, 0x41, 0xa9, 0x01, 0x68, 0x50, 0x0d, 0x04, 0x6c, 0x44, 0x6d, 0x41, 0xa2, 0x24, 0xa4, 0x40, 0x2e, 0x00, 0xc0, 0x05, 0x6c,
    0x50, 0x22, 0x02, 0x30, 0x02, 0x68, 0x3f, 0x19, 0x14, 0x2e, 0x0e, 0xc0, 0x03, 0x2c, 0x34, 0x2e, 0x00, 0xc1, 0x04, 0x70, 0x04, 0x68, 0x37, 0x19,
    0x14, 0x2e, 0x06, 0xc0, 0x04, 0x2c, 0x15, 0x50, 0x45, 0x26, 0x58, 0xa9, 0x08, 0x68, 0x2f, 0x0d, 0x14, 0x2e, 0x09, 0xc0, 0x04, 0x24, 0x84, 0x2a,
    0x2a, 0x0f, 0x14, 0x2e, 0x04, 0xc0, 0x04, 0x2c, 0x05, 0x50, 0x45, 0x26, 0x57, 0xa9, 0x07, 0x68, 0x22, 0x0d, 0x14, 0x2e, 0x08, 0xc0, 0x04, 0x24,
    0x74, 0x2a, 0x1d, 0x0f, 0x14, 0x2e, 0x77, 0xa5, 0x88, 0xa5, 0xff, 0xdf, 0x46, 0x1d, 0x06, 0x2e, 0x46, 0xa5, 0x34, 0x2e, 0x80, 0xc0, 0x04, 0x70,
    0x04, 0x68, 0x09, 0x19, 0x64, 0x3e, 0x02, 0xc0, 0x27, 0x24, 0x40, 0xc0, 0x04, 0xc0, 0x57, 0x1d, 0x46, 0xa5, 0x46, 0xa5, 0x06, 0x68, 0x06, 0x18,
    0x0c, 0xc0, 0x04, 0x24, 0x46, 0x22, 0x09, 0x1f, 0x64, 0xa5, 0x14, 0x2e, 0x14, 0x64, 0x41, 0xa9, 0x01, 0x68, 0xb6, 0x0b, 0x44, 0x6d, 0x04, 0x6c,
    0x02, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02, 0x01, 0x84, 0x63, 0xa9, 0x00, 0xc0, 0x04, 0x6c, 0x44, 0x24, 0x14, 0x64, 0x41, 0xa9, 0x01, 0x68,
    0x63, 0x0d, 0x72, 0xa9, 0x24, 0x2e, 0x74, 0x8c, 0x35, 0x2e, 0x45, 0x22, 0x54, 0xad, 0x04, 0x5c, 0x44, 0x6d, 0x41, 0xa2, 0x24, 0xa4, 0x40, 0x2e,
    0x00, 0xc0, 0x06, 0x6c, 0x60, 0x22, 0x04, 0x30, 0x04, 0x68, 0x4d, 0x19, 0x14, 0x2e, 0x0e, 0xc0, 0x05, 0x2c, 0x54, 0x2e, 0x00, 0xc1, 0x04, 0x70,
    0x04, 0x68, 0x45, 0x1b, 0x14, 0x2e, 0x06, 0xc0, 0x04, 0x2c, 0x26, 0x2e, 0x46, 0x26, 0x68, 0xa9, 0x08, 0x68, 0x3d, 0x0d, 0x14, 0x2e, 0x09, 0xc0,
    0x04, 0x24, 0x84, 0x2a, 0x38, 0x0f, 0x14, 0x2e, 0x04, 0xc0, 0x04, 0x2c, 0x36, 0x2e, 0x46, 0x26, 0x67, 0xa9, 0x07, 0x68, 0x30, 0x0d, 0x14, 0x2e,
    0x08, 0xc0, 0x04, 0x24, 0x74, 0x2a, 0x2b, 0x0f, 0x14, 0x2e, 0x54, 0x2e, 0x40, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x08, 0x18, 0x04, 0x50, 0x14, 0x8c,
    0x00, 0xc2, 0x05, 0x6c, 0x54, 0x22, 0x44, 0x2c, 0x24, 0x1e, 0x77, 0xa5, 0x88, 0xa5, 0xfe, 0xdf, 0xd8, 0x1d, 0x06, 0x2e, 0x46, 0xa5, 0x0e, 0xc0,
    0x04, 0x2c, 0x80, 0xc0, 0x04, 0x70, 0x04, 0x68, 0x0a, 0x18, 0xff, 0xc3, 0xf6, 0x7b, 0x04, 0x30, 0x02, 0xc0, 0x47, 0x24, 0x40, 0xc0, 0x03, 0xc0,
    0xeb, 0x1c, 0x46, 0xad, 0x06, 0x68, 0x06, 0x18, 0x0c, 0xc0, 0x04, 0x2c, 0x46, 0x22, 0x09, 0x1f, 0x64, 0xad, 0x14, 0x2e, 0x14, 0x64, 0x41, 0xa9,
    0x01, 0x68, 0xa8, 0x0b, 0x44, 0x6d, 0x04, 0x6c, 0x01, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02, 0x03, 0x84, 0x88, 0xa5, 0x08, 0x5c, 0x99, 0xa5,
    0x19, 0x5c, 0x04, 0x46, 0x24, 0x5c, 0x73, 0xa5, 0x83, 0x2a, 0x20, 0x11, 0x62, 0xad, 0x10, 0x50, 0x24, 0x50, 0x40, 0x2a, 0x16, 0x11, 0x34, 0x2e,
    0x21, 0x2e, 0x24, 0x2e, 0x14, 0x60, 0x42, 0xad, 0x00, 0xc0, 0x04, 0x6c, 0x41, 0x22, 0x06, 0x2e, 0xff, 0xdf, 0x17, 0x1d, 0x37, 0x2e, 0x14, 0x34,
    0x04, 0x2e, 0x14, 0x60, 0x40, 0xa5, 0x24, 0x50, 0x40, 0x2a, 0xf0, 0x17, 0x21, 0x2e, 0x34, 0x2e, 0x14, 0x60, 0x43, 0xa5, 0x04, 0x50, 0x43, 0x2a,
    0xe3, 0x16, 0x24, 0x2e, 0x03, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02, 0x02, 0x84, 0x60, 0xa5, 0x71, 0xa5, 0x82, 0xa5, 0x93, 0xa5, 0x03, 0x5c,
    0x06, 0x6c, 0x07, 0x2e, 0x18, 0x2e, 0xc8, 0x1d, 0x29, 0x2e, 0x48, 0xad, 0x00, 0xc0, 0x04, 0x6c, 0x44, 0x24, 0x44, 0xa5, 0x04, 0x68, 0x05, 0x19,
    0x24, 0x6c, 0x44, 0x54, 0x04, 0x1f, 0x14, 0x6c, 0x04, 0x6c, 0x44, 0x54, 0x54, 0x54, 0x08, 0x68, 0x42, 0x18, 0x0c, 0xc0, 0x00, 0xc0, 0x07, 0x6c,
    0x00, 0xc0, 0xb4, 0x6e, 0x74, 0x38, 0x54, 0x44, 0x40, 0x22, 0x04, 0xa5, 0x0c, 0xc0, 0x00, 0xc0, 0x15, 0x6c, 0x54, 0x34, 0x06, 0x6c, 0x56, 0x34,
    0x54, 0x44, 0x41, 0x22, 0x14, 0xa5, 0x54, 0x34, 0x00, 0xc0, 0xa4, 0x6e, 0x74, 0x38, 0x44, 0x44, 0x42, 0x22, 0x24, 0xa5, 0x54, 0x34, 0x56, 0x34,
    0x44, 0x44, 0x43, 0x22, 0x34, 0xa5, 0x54, 0x34, 0x00, 0xc0, 0xc4, 0x6e, 0x74, 0x34, 0x86, 0x2a, 0x1e, 0x13, 0x57, 0x2e, 0x00, 0xc0, 0x0d, 0x6c,
    0x00, 0xc0, 0x0c, 0x6c, 0x00, 0xc0, 0x0b, 0x6c, 0x00, 0xc0, 0x09, 0x6c, 0x64, 0x2e, 0xd4, 0x22, 0x45, 0x24, 0x54, 0x2e, 0xc4, 0x22, 0x44, 0x24,
    0x74, 0x34, 0x54, 0x2e, 0xb4, 0x22, 0x44, 0x24, 0x74, 0x34, 0x95, 0x22, 0x54, 0x24, 0x74, 0x34, 0x64, 0x2e, 0x14, 0x60, 0x46, 0xad, 0x86, 0x2a,
    0xef, 0x15, 0x64, 0x2e, 0x02, 0x80, 0x43, 0x02, 0x40, 0x06, 0x66, 0xa5, 0x77, 0xa5, 0x88, 0xa5, 0x03, 0x1d, 0x99, 0xa5, 0x40, 0x06, 0x03, 0x02,
    0x04, 0x84, 0x66, 0xa5, 0x88, 0xa5, 0x08, 0x5c, 0x99, 0xa5, 0x19, 0x5c, 0x64, 0x2e, 0x74, 0x8c, 0x42, 0x2e, 0x82, 0x22, 0x84, 0x2e, 0x94, 0x26,
    0x01, 0xc0, 0xf4, 0x63, 0x44, 0xad, 0x24, 0x5c, 0x77, 0xa5, 0x37, 0x5c, 0x76, 0x2a, 0x25, 0x11, 0x63, 0x2e, 0x00, 0x50, 0x14, 0x50, 0x40, 0x2a,
    0x17, 0x11, 0x24, 0x2e, 0x21, 0x2e, 0x24, 0x2e, 0x14, 0x60, 0x42, 0xad, 0x11, 0x8c, 0x00, 0xc2, 0x05, 0x6c, 0x51, 0x22, 0x06, 0x2e, 0xfe, 0xdf,
    0xd7, 0x1d, 0x37, 0x2e, 0x14, 0x38, 0x04, 0x2e, 0x14, 0x60, 0x40, 0xa5, 0x14, 0x50, 0x40, 0x2a, 0xef, 0x17, 0x21, 0x2e, 0x24, 0x2e, 0x25, 0x50,
    0x54, 0x22, 0x42, 0xad, 0x34, 0x2e, 0x14, 0x60, 0x43, 0xa5, 0x34, 0x50, 0x43, 0x2a, 0xde, 0x16, 0x04, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02,
    0x04, 0x84, 0x66, 0xa5, 0x88, 0xa5, 0x08, 0x5c, 0x99, 0xa5, 0x19, 0x5c, 0x64, 0x2e, 0x74, 0x8c, 0x42, 0x2e, 0x82, 0x22, 0x84, 0x2e, 0x94, 0x26,
    0x01, 0xc0, 0xf4, 0x63, 0x44, 0xad, 0x24, 0x5c, 0x77, 0xa5, 0x37, 0x5c, 0x76, 0x2a, 0x25, 0x11, 0x63, 0x2e, 0x00, 0x50, 0x14, 0x50, 0x40, 0x2a,
    0x17, 0x11, 0x24, 0x2e, 0x21, 0x2e, 0x24, 0x2e, 0x14, 0x60, 0x42, 0xad, 0x11, 0x8c, 0x00, 0xc2, 0x05, 0x6c, 0x51, 0x22, 0x06, 0x2e, 0xfe, 0xdf,
    0x9b, 0x1d, 0x37, 0x2e, 0x14, 0x38, 0x04, 0x2e, 0x14, 0x60, 0x40, 0xa5, 0x14, 0x50, 0x40, 0x2a, 0xef, 0x17, 0x21, 0x2e, 0x24, 0x2e, 0x25, 0x50,
    0x54, 0x22, 0x42, 0xad, 0x34, 0x2e, 0x14, 0x60, 0x43, 0xa5, 0x34, 0x50, 0x43, 0x2a, 0xde, 0x16, 0x04, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02,
    0x05, 0x84, 0x66, 0xa5, 0x88, 0xa5, 0x08, 0x5c, 0x99, 0xa5, 0x19, 0x5c, 0x44, 0x4d, 0x24, 0x5c, 0x64, 0x2e, 0x74, 0x8c, 0x43, 0x2e, 0x83, 0x22,
    0x84, 0x2e, 0x94, 0x26, 0x01, 0xc0, 0xf4, 0x63, 0x44, 0xad, 0x34, 0x5c, 0x77, 0xa5, 0x47, 0x5c, 0x76, 0x2a, 0x2f, 0x11, 0x62, 0x2e, 0x00, 0x50,
    0x15, 0x50, 0x50, 0x2a, 0x21, 0x11, 0x34, 0x2e, 0x06, 0x2e, 0xfe, 0xdf, 0x65, 0x1d, 0x27, 0x2e, 0x44, 0xad, 0x25, 0x50, 0x54, 0x2a, 0x11, 0x15,
    0x04, 0x2e, 0x31, 0x2e, 0x34, 0x2e, 0x14, 0x60, 0x43, 0xad, 0x00, 0xc0, 0x04, 0x6c, 0x41, 0x22, 0x06, 0x2e, 0xfe, 0xdf, 0x55, 0x1d, 0x27, 0x2e,
    0x25, 0x50, 0x54, 0x26, 0x14, 0x34, 0x04, 0x2e, 0x14, 0x60, 0x40, 0xa5, 0x14, 0x50, 0x40, 0x2a, 0xe5, 0x17, 0x06, 0x2e, 0x34, 0x2e, 0x35, 0x50,
    0x54, 0x22, 0x43, 0xad, 0x24, 0x2e, 0x14, 0x60, 0x42, 0xa5, 0x44, 0x50, 0x42, 0x2a, 0xd4, 0x16, 0x05, 0x80, 0x43, 0x02, 0x40, 0x06, 0x03, 0x02,
    0x04, 0x84, 0x61, 0xa5, 0x77, 0xa5, 0x17, 0x5c, 0x88, 0xa5, 0x28, 0x5c, 0x90, 0xa5, 0x16, 0x2e, 0xff, 0xdf, 0x72, 0x1d, 0x09, 0x2e, 0x00, 0xc0,
    0x04, 0x6c, 0x44, 0x24, 0x44, 0xa5, 0x04, 0x68, 0x05, 0x19, 0x24, 0x6c, 0x04, 0x54, 0x04, 0x1f, 0x14, 0x6c, 0x04, 0x6c, 0x04, 0x54, 0x14, 0x54,
    0x0c, 0xc0, 0x00, 0xc0, 0x06, 0x6c, 0x00, 0xc0, 0xb4, 0x6e, 0x64, 0x38, 0x14, 0x44, 0x15, 0x2e, 0x45, 0x22, 0x54, 0xa5, 0x0c, 0xc0, 0x00, 0xc0,
    0x15, 0x6c, 0x54, 0x34, 0x07, 0x6c, 0x57, 0x34, 0x14, 0x44, 0x18, 0x50, 0x48, 0x22, 0x84, 0xa5, 0x54, 0x34, 0x00, 0xc0, 0xa4, 0x6e, 0x64, 0x38,
    0x04, 0x44, 0x28, 0x50, 0x48, 0x22, 0x84, 0xa5, 0x54, 0x34, 0x57, 0x34, 0x04, 0x44, 0x07, 0x2e, 0x47, 0x22, 0x74, 0xa5, 0x54, 0x34, 0x00, 0xc0,
    0xc4, 0x6e, 0x64, 0x34, 0x00, 0xc0, 0x04, 0x6c, 0x44, 0x2c, 0x24, 0x70, 0x04, 0x68, 0x00, 0xc0, 0x7e, 0x19, 0x14, 0x2e, 0x74, 0x8c, 0x4c, 0x2e,
    0x28, 0x50, 0x8c, 0x22, 0x84, 0x2e, 0x04, 0x26, 0x01, 0xc0, 0xf4, 0x63, 0x44, 0xad, 0x34, 0x5c, 0x14, 0x50, 0x41, 0x2a, 0x70, 0x11, 0x1e, 0x2e,
    0x00, 0xc0, 0x03, 0x6c, 0x2b, 0x50, 0x0b, 0x2a, 0x61, 0x11, 0xc4, 0x2e, 0x00, 0xc0, 0x04, 0x6c, 0x42, 0x24, 0x00, 0xc0, 0x01, 0x6c, 0x0c, 0xc0,
    0x00, 0xc0, 0x1d, 0x6c, 0x00, 0xc0, 0x0a, 0x6c, 0xc4, 0x2e, 0xc5, 0x2e, 0x15, 0x60, 0x5c, 0xad, 0x14, 0x8c, 0x00, 0xc2, 0x05, 0x6c, 0x54, 0x22,
    0x49, 0x2c, 0x92, 0x2a, 0x3a, 0x11, 0x94, 0x2e, 0x00, 0xc0, 0x04, 0x6c, 0x44, 0x24, 0x94, 0x2a, 0x34, 0x17, 0x94, 0x2e, 0x01, 0xc0, 0x0e, 0x68,
    0x30, 0x10, 0x01, 0xc0, 0x06, 0x6c, 0xe6, 0x26, 0x66, 0xad, 0x01, 0xc0, 0x88, 0x6d, 0x86, 0xa6, 0x27, 0xa4, 0x14, 0x22, 0x44, 0x24, 0x01, 0xc0,
    0x08, 0x6c, 0x68, 0x26, 0x84, 0xaa, 0x24, 0xa4, 0x47, 0x22, 0x67, 0x90, 0x01, 0xc0, 0x15, 0x6d, 0x56, 0xa6, 0x25, 0xa4, 0x94, 0x2e, 0xa4, 0x22,
    0x44, 0x24, 0x84, 0xaa, 0x24, 0xa4, 0x45, 0x22, 0x65, 0x90, 0x02, 0xc0, 0x04, 0x6e, 0x46, 0xa6, 0x26, 0xa4, 0x94, 0x2e, 0x34, 0x22, 0x44, 0x24,
    0x84, 0xaa, 0x24, 0xa4, 0x46, 0x22, 0x66, 0x90, 0x77, 0xa5, 0xd7, 0x34, 0x55, 0xa5, 0xd5, 0x34, 0x66, 0xa5, 0xd6, 0x34, 0x0e, 0x1f, 0xb4, 0x2e,
    0x14, 0x22, 0x44, 0x24, 0xd4, 0x34, 0x94, 0x2e, 0xa4, 0x22, 0x44, 0x24, 0xd4, 0x34, 0x94, 0x2e, 0x34, 0x22, 0x44, 0x24, 0xd4, 0x34, 0xb4, 0x2e,
    0x14, 0x60, 0x4b, 0xa5, 0x0b, 0x2a, 0xae, 0x17, 0xc4, 0x2e, 0x35, 0x50, 0x54, 0x22, 0x4c, 0xad, 0xe4, 0x2e, 0x14, 0x60, 0x4e, 0xa5, 0x17, 0x50,
    0x7e, 0x2a, 0x95, 0x16, 0x04, 0x80, 0x43, 0x02, 0x40, 0x06,
};
static const uint16_t mix_sites[18] = {0x65e, 0x676, 0x716, 0x73a, 0x81a, 0x866, 0x8ce, 0x8d2, 0x8d6, 0x8da,
                                       0xa5c, 0xab0, 0xb16, 0xb42, 0xb4e, 0xb54, 0xb5e, 0xb7a};
enum { MS_CNT, MS_TAB, MS_CNT2, MS_TAB2, MS_BUF8, MS_FLIP, MS_BUF8B, MS_PALR, MS_PALG, MS_PALB,
       MS_BUF8C, MS_FLIP2, MS_FLAGS, MS_PALB2, MS_FOGLO, MS_PALR2, MS_PALG2, MS_FOGHI };

static struct {
    uint32_t cnt, tab, flip, palr, palg, palb, flags, foglo, foghi;
    uint32_t feat[MIXF_N];
    uint32_t tot[MIXF_N];               /* feat summed over every slice (stats) */
    uint32_t calls, refused;
} mixd;

static uint32_t mix_site_value(Emu *e, uint32_t a)
{
    const uint16_t ext = mem_read16(e, a), ld = mem_read16(e, a + 2);
    return ((uint32_t)(ext & 0x1FFF) << 6) | ((ld >> 4) & 0x3F);
}

/* The RAM code is the m!x compositor: read its data addresses. 0: something else is there. */
static int mix_code_ok(Emu *e)
{
    if (e->dev.a0ram_size < 0xc24) return 0;
    const uint8_t *ram = e->a0ram;
    int k = 0;
    for (uint32_t a = 0x55a; a < 0xc24; a++) {
        if (k < 18 && a == mix_sites[k]) {                  /* "ext imm13 ; ld.w %rd, imm6": the data address */
            const uint32_t o = a - 0x55a;
            if ((ram[a + 1] >> 5) != 6) return 0;
            if (((ram[a + 2] | ram[a + 3] << 8) & ~0x3F0u) != (uint32_t)(mix_ref[o + 2] | mix_ref[o + 3] << 8)) return 0;
            a += 3; k++;
            continue;
        }
        if (ram[a] != mix_ref[a - 0x55a]) return 0;
    }
    uint32_t v[18];
    for (k = 0; k < 18; k++) v[k] = mix_site_value(e, mix_sites[k]);
    if (v[MS_CNT2] != v[MS_CNT] || v[MS_TAB2] != v[MS_TAB] || v[MS_FLIP2] != v[MS_FLIP] || v[MS_PALR2] != v[MS_PALR] ||
        v[MS_PALG2] != v[MS_PALG] || v[MS_PALB2] != v[MS_PALB])
        return 0;
    mixd.cnt = v[MS_CNT]; mixd.tab = v[MS_TAB]; mixd.flip = v[MS_FLIP]; mixd.palr = v[MS_PALR]; mixd.palg = v[MS_PALG];
    mixd.palb = v[MS_PALB]; mixd.flags = v[MS_FLAGS]; mixd.foglo = v[MS_FOGLO]; mixd.foghi = v[MS_FOGHI];
    return 1;
}

/* ROM 0x2000f46: unsigned divide by shift and subtract; returns the remainder (x % 0 = x), counts its rounds */
static uint32_t mix_urem(uint32_t n, uint32_t d)
{
    uint32_t bit = 1, sh = 0, it = 0;
    while (d < n && bit && (int32_t)d >= 0) { d <<= 1; bit <<= 1; sh++; }
    while (bit) { if (n >= d) n -= d; bit >>= 1; d >>= 1; it++; }
    mixd.feat[MIXF_DIVSH] += sh; mixd.feat[MIXF_DIVIT] += it;
    return n;
}

/* The sprite list, read once per slice: within a slice nothing else runs, so this is what the original reads pixel by pixel. */
typedef struct {
    uint32_t img;
    const uint8_t *data;                /* img + 6 + off when the image is in the ROM (fast path), else NULL */
    uint16_t x, y, pal, fl, off;
    uint8_t w, h, stride, mod;
} MixSpr;
static MixSpr *mix_spr;                 /* 255 entries, in PSRAM on the board */
static int mix_nspr;

static inline uint8_t mix_rd8(Emu *e, uint32_t a)
{
    const uint32_t o = a - e->dev.rom_base;
    if (o < e->dev.rom_size && FAST_R_OK(e)) return *rom_ptr(e, o);
    if (a < e->dev.a0ram_size) return e->a0ram[a];
    return mem_read8(e, a);
}

static int mix_load_sprites(Emu *e)
{
    if (!mix_spr) { mix_spr = (MixSpr *)heap_caps_malloc(255 * sizeof(MixSpr), MALLOC_CAP_SPIRAM); if (!mix_spr) return 0; }
    const int n = mem_read8(e, mixd.cnt);
    for (int i = 0; i < n; i++) {
        const uint32_t ent = mixd.tab + (uint32_t)i * 20;
        MixSpr *s = &mix_spr[i];
        s->img = mem_read32(e, ent);
        s->x = mem_read16(e, ent + 4); s->y = mem_read16(e, ent + 6);
        s->w = mem_read8(e, ent + 8); s->h = mem_read8(e, ent + 9);
        s->pal = mem_read16(e, ent + 0xc); s->fl = mem_read16(e, ent + 0xe); s->off = mem_read16(e, ent + 0x10);
        s->data = NULL; s->stride = 0; s->mod = 0;
        if (s->img) {
            s->stride = mix_rd8(e, s->img); s->mod = mix_rd8(e, s->img + 2);
            const uint32_t o = s->img + 6 + s->off - e->dev.rom_base;
            if (s->img - e->dev.rom_base < e->dev.rom_size && o < e->dev.rom_size - 0x10000 && FAST_R_OK(e) &&
                (o >> ROM_GRAN_SHIFT) == ((o + 0x8000) >> ROM_GRAN_SHIFT))
                s->data = rom_ptr(e, o);    /* the whole image inside one granule (at most 255 x 255 bytes from it) */
        }
    }
    mix_nspr = n;
    return 1;
}

/* RAM 0x55a: pixel (x, y) of sprite s (4 or 8 bits, flips, transpose) */
static uint32_t mix_sample(Emu *e, const MixSpr *s, uint32_t x, uint32_t y)
{
    uint32_t *f = mixd.feat;
    const uint16_t fl = s->fl;
    f[MIXF_SAMPLE]++;
    if (s->img - e->dev.rom_base < e->dev.rom_size) f[MIXF_ROMIMG]++;
    x &= 0xFF; y &= 0xFF;
    if (fl & 0x40) { uint32_t t = x; x = y; y = t; f[MIXF_F40]++; }
    if (fl & 0x20) { y = (s->h - y - 1) & 0xFF; f[MIXF_F20]++; }
    if (fl & 0x10) { x = (s->w - x - 1) & 0xFF; f[MIXF_F10]++; }
    uint32_t at;
    if (fl & 0x8000) { f[MIXF_8BPP]++; at = x + y * s->stride; }
    else {
        f[(x & 1) ? MIXF_ODD : MIXF_EVEN]++;
        if ((fl & 0x400) && y == 0 && x <= 4 && (fl & 0x800)) { f[MIXF_SPECIAL]++; return 0; }
        at = (x >> 1) + y * (uint32_t)(s->stride >> 1);
    }
    const uint8_t b = (s->data && at < 0x8000) ? s->data[at] : mix_rd8(e, s->img + 6 + s->off + at);
    if (fl & 0x8000) return b;
    return (x & 1) ? (uint32_t)(b >> 4) : (uint32_t)(b & 0xF);
}

static inline uint16_t mix_fb_read(Emu *e, uint32_t a)
{
    const uint32_t o = a - L27_IRAM_BASE;
    if (o < L27_IRAM_SIZE - 1) return (uint16_t)(e->l27.iram[o] | e->l27.iram[o + 1] << 8);
    return mem_read16(e, a);
}
static inline void mix_fb_write(Emu *e, uint32_t a, uint16_t v)
{
    const uint32_t o = a - L27_IRAM_BASE;
    if (o < L27_IRAM_SIZE - 1) { wlog_write(e, e->l27.iram + o, 2); e->l27.iram[o] = (uint8_t)v; e->l27.iram[o + 1] = (uint8_t)(v >> 8); return; }
    mem_write16(e, a, v);
}

/* RAM 0x710: the 16-bit colour at screen (x, y): the topmost sprite that is not clear there */
static uint32_t mix_pixel16(Emu *e, uint32_t x, uint32_t y)
{
    uint32_t *f = mixd.feat;
    const int32_t xs = (int16_t)x, ys = (int16_t)y;
    int32_t i = (int16_t)(mix_nspr - 1);
    if (i < 0) { f[MIXF_PCALL0]++; return 0; }
    const uint32_t idx = (uint16_t)(xs + (ys << 7));
    for (; i >= 0; i--) {
        const MixSpr *s = &mix_spr[i];
        f[MIXF_SPR]++;
        if (!s->img) { f[MIXF_S_IMG0]++; continue; }
        const uint16_t fl = s->fl;
        if (fl & 0x4000) { f[MIXF_S_4000]++; continue; }
        const int32_t dy = (int16_t)(ys - (int32_t)s->y);
        if (dy < 0) { f[MIXF_S_DYN]++; continue; }
        if ((int32_t)s->h <= dy) { f[MIXF_S_DYH]++; continue; }
        const int32_t dx = (int16_t)(xs - (int32_t)s->x);
        if (dx < 0) { f[MIXF_S_DXN]++; continue; }
        if ((int32_t)s->w <= dx) { f[MIXF_S_DXW]++; continue; }
        if (fl & 0x1000) { f[MIXF_FB]++; return mix_fb_read(e, 0x8000 + idx * 2); }
        uint32_t p = mix_sample(e, s, (uint32_t)dx, (uint32_t)dy) & 0xFF;
        if (fl & 0x2000) {                       /* ROM 0x2000fa0 (signed remainder): its operands are never negative here */
            f[MIXF_MOD]++;
            p = mix_urem(p ^ 0xFFFF, s->mod) & 0xFFFF;
        }
        if (p) { f[MIXF_HIT]++; return (p + s->pal) & 0xFFFF; }
        f[MIXF_CLEAR]++;
    }
    f[MIXF_NONE]++;
    return 0;
}

/* ---- a call in slices ------------------------------------------------------------------------------------------------------
 * A full redraw is 16384 pixels; on the board that is a good part of a second of native work, during which nothing else
 * would run (a 288 ms gap was measured). So a call is done some rows at a time: after MIX_SLICE_PIX pixels the time of those
 * rows passes (hle_charge) with the CPU still at the routine's entry, interrupts run as on the toy, and the next step at the
 * entry carries on. Another call there (other stack or arguments) takes the job's place and starts from its beginning. */
#ifndef MIX_SLICE_PIX
#define MIX_SLICE_PIX 1024
#endif
static struct {
    int active, phase;                  /* 0: compose rows, 1: rows to the panel */
    uint32_t pc, sp, y0, y1, x0, x1;
    uint32_t y, idx;
    int quick;                          /* answers a key press on a quiet screen: passes at a fraction of its time (below) */
    uint64_t began;                     /* when it began (mixq_key_in_job) */
} mixjob;

/* ---- a key on a quiet screen: its redraw does not wait (the Meets / On's rule, meets/meets_keys.h) -------------------------------
 * A redraw passes at the toy's own drawing time, and the picture is complete only at its end: 120-180 ms after the key for one
 * icon of the menu, 370-400 ms for the menu opening (PC, 14 December), where the game itself needs 20-30 ms. The user wants the
 * menus quicker than on the toy, and scenes that go faster while keys are spammed are as wanted ("This is by design. This is
 * NOT a fault", 14 December). So a redraw that answers a key (begun within MIXQ_ANSWER_CYC of a key being given to the game; on
 * the board the game begins a full-screen redraw 93-119 ms after the key) on a quiet screen passes at MIXQ_PCT of its time.
 * Quiet: fewer than two redraws of the game's own (begun later than that after a key) in the MIXQ_STILL_CYC before the press
 * that begins a row of presses (l27.h); within the row only ever switched off.
 * The board needs its own time for such a redraw, and the game's clock has to pass it: see mix_try.
 * (Tried and taken out, 14 December: "a key's picture first", the same time owed after the picture. Right on the PC; on the
 * board it felt no quicker and the user heard a sound fault at the food / item selection.)
 * 30 MHz: 3,000,000 cycles are 100 ms. */
#define MIXQ_ANSWER_CYC 6000000u
#define MIXQ_STILL_CYC 13500000u
#define MIXQ_PCT 5u
#define MIXQ_SAME_CYC 1500000u
static struct {
    uint32_t quick, plain;              /* redraws that answered a key on a quiet screen / all others, for the board's status line */
    uint8_t off;                        /* switched off (the PC tests) */
    uint8_t still;                      /* the row of presses in hand began on a quiet screen */
    uint64_t own[2], row;               /* when the game's last two own redraws began; the row `still` was judged for */
    uint32_t slice_paid, slice_toy;     /* the last slice of such a redraw: the time it took, and what it takes on the toy */
    uint8_t topup;                      /* ... and that slice is to be made up to the board's own time for it (mix_try) */
    uint8_t nocut;                      /* the PC tests: a key does not cut the redraw under way short (mixq_key_in_job) */
} mixq;
uint8_t mix_slice_ran;                  /* a slice of native drawing was done: the board looks at its clock after each (runCpu) */
void mix_quick_rule(int on) { mixq.off = !on; }   /* the PC tests: on / off */
void mix_quick_cut(int on) { mixq.nocut = !on; }
static uint32_t mixq_own_pix, mixq_same_cyc = MIXQ_SAME_CYC;   /* the PC tests: the earlier builds' ways of counting own redraws */
static uint8_t mixh_all;                                       /* the PC tests: presses are metered on every screen */
static uint8_t mixh_asleep_only;                               /* the PC tests: only time asleep counts as rest (the earlier builds) */
void mix_test_rest(int asleep_only) { mixh_asleep_only = (uint8_t)asleep_only; }
void mix_test_own(uint32_t pix, uint32_t same_cyc, int meter_all) { mixq_own_pix = pix; mixq_same_cyc = same_cyc; mixh_all = (uint8_t)meter_all; }
/* Is the row of presses in hand on a quiet screen? Judged at the row's first press, within the row only ever switched off. */
static int mixq_row_still(void)
{
    const uint64_t row = l27_key_row_cyc, key = l27_key_cyc;
    if (mixq.row != row) {
        mixq.row = row;
        mixq.still = !(mixq.own[0] && mixq.own[0] <= row && row - mixq.own[0] < MIXQ_STILL_CYC);
    } else if (mixq.own[0] && mixq.own[0] <= key && key - mixq.own[0] < MIXQ_STILL_CYC) mixq.still = 0;
    return mixq.still;
}
void mix_quick_counts(uint32_t *quick, uint32_t *plain) { *quick = mixq.quick; *plain = mixq.plain; }
/* ---- the key hand-over (the Meets / On's, meets/meets_keys.h; goes with the rule above) ----
 * With the drawing time dropped the game takes every press of a row at once, eight to ten a second, and its key chime (four
 * notes, 115 ms) is started again before it is over: "the beeps go long and overlap" while a snack is fed with quick presses
 * (user, board, 14 December; on the PC 14 of 31 chimes cut short, one note 128 ms for 23). The Meets / On never gives its game
 * the keys as the thumb makes them: a press is given and held down long enough to count; the next one is held back until the
 * redraw that press set off is over (the game has rested MIXH_QUIET since its last redraw; a press that sets none off: MIXH_START)
 * and the key has been up MIXH_GAP, and is then given as a new press. One press of a key waits at most; it is dropped when the
 * game stays busy for MIXH_BUSY. On a screen that redraws all the time (MIXH_ANIM_BURSTS pictures begun in MIXH_ANIM before a
 * press after a pause, MIXH_ANIM_MANY otherwise or since the press was taken) nothing is held back until the keys have rested.
 * A redraw here: a native drawing job under way; a picture: one that goes to the LCD (0xa98). Resting: no job under way.
 * The Meets / On's values in milliseconds, but the m!x begins a key's redraw up to 120 ms after the key (the Meets / On: 40).
 * One thing is the m!x's own: its answer to a press is a chime that outlasts the redraw (the Meets / On's beep is over long before
 * its redraw is), and with the rule above alone 14 of 31 chimes were still cut on the PC, presses given 95 ms apart. So the answer
 * is over only when the chime is too: a sound that began within MIXH_CHIME_BEGINS of the press being given, until it has been
 * silent MIXH_CHIME_REST, MIXH_CHIME_MAX after the press at most (a scene's music does not hold presses back).
 * A press that waited acts on the screen that is up when it is given (the toy throws a press made during a redraw away). */
#define MIXH_CHIME_BEGINS (60u * MIXH_MS)
#define MIXH_CHIME_REST (30u * MIXH_MS)
#define MIXH_CHIME_MAX (300u * MIXH_MS)
#define MIXH_MS 30000u
#define MIXH_HOLD (45u * MIXH_MS)
#define MIXH_TAKEN (40u * MIXH_MS)
#define MIXH_GAP (50u * MIXH_MS)
#define MIXH_QUIET (40u * MIXH_MS)
#define MIXH_START (120u * MIXH_MS)
#define MIXH_BUSY (2000u * MIXH_MS)
#define MIXH_PAUSE (300u * MIXH_MS)
#define MIXH_ANIM (300u * MIXH_MS)
#define MIXH_ANIM_BURSTS 4
#define MIXH_ANIM_MANY 8
static uint32_t mix_shown_begun;        /* redraws to the LCD begun */
static struct {
    uint8_t live, before, waiting, down, was_up, taken;
    uint8_t busy, busy_redraw, busy_bursts, animated, chime;
    unsigned tone_seen;
    uint64_t given;
    uint32_t shown_seen;
    uint64_t last, quiet, busy_from, last_key;
    uint64_t since[3], down_at[3], up_at[3], burst[MIXH_ANIM_MANY];
} mixh;
static uint8_t mixh_off;
void mix_hand_over(int on) { mixh_off = !on; }   /* the PC tests: on / off */
static int mixh_on(void)
{
    if (!mixq.off && !mixh_off) return 1;
    mixh.live = 0;
    return 0;
}
static void mixh_tick(Emu *e)
{
    const uint64_t now = e->cycles;
    const uint8_t keys = l27_keys_raw;
    if (!mixh.live) {                   /* the first tick (or switched on): carry on from the keys as they are */
        memset(&mixh, 0, sizeof mixh);
        mixh.live = 1; mixh.before = keys; mixh.down = e->btn_mask; mixh.taken = e->btn_mask; mixh.last = now; mixh.last_key = now;
        mixh.shown_seen = mix_shown_begun;
        for (int i = 0; i < 3; i++) mixh.down_at[i] = now;
    }
    const uint64_t dt = now - mixh.last;
    mixh.last = now;
    const int after_pause = now - mixh.last_key >= MIXH_PAUSE;
    const int redraw = mixjob.active;
    /* Resting was "asleep, no job". But the m!x's games wait for their next frame in a loop and never sleep: in Sanrio's
     * catching game a press held the next one back for MIXH_BUSY and then dropped it ("First A press would work, second one
     * wouldnt", the user, 14 December; 6 of 11 presses made in pairs were given on the PC). So: no job under way. */
    if (redraw) mixh.quiet = 0; else if (e->halted || !mixh_asleep_only) mixh.quiet += dt;
    if (mix_shown_begun != mixh.shown_seen) {             /* a picture begins */
        mixh.shown_seen = mix_shown_begun;
        for (int i = MIXH_ANIM_MANY - 1; i > 0; i--) mixh.burst[i] = mixh.burst[i - 1];
        mixh.burst[0] = now + 1;
        if (mixh.busy && mixh.busy_bursts < 255) mixh.busy_bursts++;
    }
    if (!mixh.chime && mixh.given && now - mixh.given <= MIXH_CHIME_BEGINS && e->tone_ev_w != mixh.tone_seen && e->tone_on) mixh.chime = 1;
    int sounding = 0;
    if (mixh.chime) {
        sounding = now - mixh.given < MIXH_CHIME_MAX
            && (e->tone_on || (e->tone_ev_w && now - e->tone_ev[(e->tone_ev_w - 1) % TONE_EV_N].cyc < MIXH_CHIME_REST));
        if (!sounding) mixh.chime = 0;
    }
    if (mixh.busy) {
        const uint64_t age = now - mixh.busy_from;
        if (redraw) mixh.busy_redraw = 1;
        if (mixh.busy_bursts >= MIXH_ANIM_MANY) { mixh.busy = 0; mixh.animated = 1; }   /* not the redraw of a key: the screen is animated */
        if (!sounding && (mixh.busy_redraw ? mixh.quiet >= MIXH_QUIET : age >= MIXH_START)) mixh.busy = 0;
        else if (age >= MIXH_BUSY) { mixh.busy = 0; mixh.waiting = 0; }
    }
    for (int i = 0; i < 3; i++) {
        const uint8_t bit = (uint8_t)(1u << i);
        if ((keys & bit) && !(mixh.before & bit)) { mixh.waiting |= bit; mixh.since[i] = now; }   /* pressed: to be given */
        if (mixh.down & bit) {
            if (!(mixh.taken & bit) && now - mixh.down_at[i] >= MIXH_TAKEN) {
                mixh.taken |= bit;
                if (!mixh.animated) { mixh.busy = 1; mixh.busy_redraw = 0; mixh.busy_from = now; mixh.quiet = 0; mixh.busy_bursts = 0; }
            }
            if (now - mixh.down_at[i] >= MIXH_HOLD && (!(keys & bit) || (mixh.waiting & bit))) {   /* let go (or the next press waits) */
                mixh.down &= (uint8_t)~bit; mixh.up_at[i] = now; mixh.was_up |= bit;
            }
        }
        if ((mixh.waiting & bit) && !(mixh.down & bit) && !mixh.busy && (!(mixh.was_up & bit) || now - mixh.up_at[i] >= MIXH_GAP)) {
            mixh.waiting &= (uint8_t)~bit; mixh.down |= bit; mixh.down_at[i] = now; mixh.taken &= (uint8_t)~bit;
            mixh.given = now; mixh.tone_seen = e->tone_ev_w; mixh.chime = 0;
            const uint64_t oldest = mixh.burst[(after_pause ? MIXH_ANIM_BURSTS : MIXH_ANIM_MANY) - 1];
            mixh.animated = oldest && now + 1 - oldest <= MIXH_ANIM;
        }
    }
    if (keys || mixh.down) mixh.last_key = now;
    mixh.before = keys;
    const uint8_t gave = (uint8_t)(mixh.down & ~e->btn_mask);
    if (mixh.down != e->btn_mask) l27_buttons_give(e, mixh.down);
    /* The hand-over goes with the rule above: where that rule drops no drawing time (the screen redraws by itself) the game
     * takes presses at the toy's own pace, and holding them back only loses them. Gift's wrapping game counts A presses and
     * does not sleep between its frames, so "the redraw the press set off" was never seen to end: of 67 presses, six a
     * second, 32 reached it (52 with the 20:16 build) and the round ended a step or two below what the toy's pace gives;
     * "its impossible to get a perfect score ... the presses are coming in way too slow" (user, 14 December). Now 67. */
    if (gave && !mixh_all && !mixq_row_still()) mixh.animated = 1;
}

static int mixq_job_begins(Emu *e, uint32_t box)
{
    const uint64_t now = e->cycles, key = l27_key_cyc;
    if (key && key <= now && now - key < MIXQ_ANSWER_CYC) return mixq_row_still() && !mixq.off;
    /* The game's own redraws are counted as pictures: jobs that begin within MIXQ_SAME_CYC of the one before are one redraw.
     * The baby's room draws eight or ten sprite boxes (90 or 195 pixels, 1.6 ms apart) before each picture of its walk, and
     * counted one by one they made that room "not quiet" at every third step. (First answer, flashed 14 December 20:16: leave
     * boxes under 512 pixels out. But Gift's wrapping game ticks ten times a second with a job that draws nothing, so it then
     * counted as a quiet screen and its redraws passed at MIXQ_PCT: 2.6 s of drawing in a round where the toy's pace has
     * 6.3 s, A pressed six times a second on the PC, and the round was over sooner.) */
    if (box >= mixq_own_pix) {
        if (mixq.own[1] && now - mixq.own[1] < mixq_same_cyc) mixq.own[1] = now;
        else { mixq.own[0] = mixq.own[1]; mixq.own[1] = now; }
    }
    return 0;
}

/* A key given while a redraw of the game's own is under way. The game sees the key only after that redraw: in the room, while
 * the pet walks, that is a 20,240-pixel redraw of 327 ms every 505 ms, so two presses in three wait for it, and the menu's own
 * redraw then begins later than MIXQ_ANSWER_CYC after the key and passes at the toy's pace as well. A from the room took up to
 * 0.69 s to the menu where a press between two redraws takes 0.05 s (PC, 14 December; the user: "sometimes theres a delay
 * before the menu comes up"). So on a quiet screen the rest of the redraw under way passes at MIXQ_PCT too (the Meets / On: a
 * key-down drops the drawing wait in hand), and the redraw that answers the key begins inside the window. Quiet is judged as
 * above, for the row, at this key: the redraw under way is the last of the game's own, own[0] the one before it. */
static int mixq_key_in_job(Emu *e)
{
    const uint64_t now = e->cycles, key = l27_key_cyc;
    if (mixq.off || mixq.nocut || !key || key <= mixjob.began || key > now || now - key >= MIXQ_ANSWER_CYC) return 0;
    return mixq_row_still();
}

/* compose rows from mixjob.y; returns 1 when the last row is done */
static int mix_compose_rows(Emu *e, uint32_t budget)
{
    uint32_t *f = mixd.feat, n = 0;
    const uint32_t x0 = mixjob.x0, x1 = mixjob.x1, y1 = mixjob.y1;
    const uint32_t stride = (x0 - x1 + 0x7F) & 0xFFFF;
    uint32_t y = mixjob.y, idx = mixjob.idx;
    for (;;) {
        f[MIXF_CROW]++;
        if (x0 <= x1) {
            for (uint32_t x = x0;; ) {
                f[MIXF_CPIX]++;
                const uint32_t a = 0x8000 + idx * 2;
                idx = (idx + 1) & 0xFFFF;
                mix_fb_write(e, a, (uint16_t)mix_pixel16(e, x, y));
                n++;
                x = (x + 1) & 0xFF;
                if (x > x1) break;
            }
        }
        idx = (idx + stride) & 0xFFFF;
        y = (y + 1) & 0xFF;
        if (y > y1) return 1;
        if (n >= budget) { mixjob.y = y; mixjob.idx = idx; return 0; }
    }
}

static void mix_panel_window(Emu *e)
{
    const int flip = mem_read8(e, mixd.flip) != 0;
    const uint32_t co = flip ? 2 : 0, ro = flip ? 1 : 0;
    const uint32_t C = e->dev.lcd_cmd_addr, D = e->dev.lcd_data_addr;
    mem_write16(e, C, 0x2b);
    mem_write8(e, D, (uint8_t)(mixjob.y0 + ro)); mem_write8(e, D, 0); mem_write8(e, D, (uint8_t)(mixjob.y1 + ro));
    mem_write16(e, C, 0x2a);
    mem_write8(e, D, (uint8_t)(mixjob.x0 + co)); mem_write8(e, D, 0); mem_write8(e, D, (uint8_t)(mixjob.x1 + co));
    mem_write8(e, C, 0x2c);
}

/* panel rows from mixjob.y; returns 1 when the last row is done */
static int mix_panel_rows(Emu *e, uint32_t budget)
{
    uint32_t *f = mixd.feat, n = 0;
    const uint32_t x0 = mixjob.x0, x1 = mixjob.x1, y1 = mixjob.y1, D = e->dev.lcd_data_addr;
    const uint32_t stride = (x0 - x1 + 0x7F) & 0xFFFF;
    uint32_t y = mixjob.y, idx = mixjob.idx;
    for (;;) {
        f[MIXF_LROW]++;
        if (x0 <= x1) {
            const uint32_t lo = mix_rd8(e, mixd.foglo), hi = mix_rd8(e, mixd.foghi);
            for (uint32_t x = x0;; ) {
                const uint32_t v = mix_fb_read(e, 0x8000 + idx * 2);
                idx = (idx + 1) & 0xFFFF;
                const uint32_t r = mix_rd8(e, mixd.palr + v), g = mix_rd8(e, mixd.palg + v), b = mix_rd8(e, mixd.palb + v);
                if (lo <= v && hi > v && y <= 0x40) {
                    f[MIXF_LFOG]++;
                    const int32_t k = (int32_t)((0x40 - y) & 0xFFFF), w = 0x40 - k;
                    mem_write8(e, D, (uint8_t)((k * 0x58 + (int32_t)r * w) >> 6));
                    mem_write8(e, D, (uint8_t)((k * 0x51 + (int32_t)g * w) >> 6));
                    mem_write8(e, D, (uint8_t)((k * 0xa0 + (int32_t)b * w) >> 6));
                } else {
                    f[MIXF_LPIX]++;
                    mem_write8(e, D, (uint8_t)r); mem_write8(e, D, (uint8_t)g); mem_write8(e, D, (uint8_t)b);
                }
                n++;
                x = (x + 1) & 0xFF;
                if (x > x1) break;
            }
        } else f[MIXF_LROWSKIP]++;
        idx = (idx + stride) & 0xFFFF;
        y = (y + 1) & 0xFF;
        if (y > y1) return 1;
        if (n >= budget) { mixjob.y = y; mixjob.idx = idx; return 0; }
    }
}

static uint32_t mix_cycles(void)
{
    uint64_t c = 0;
    for (int k = 0; k < MIXF_N; k++) c += (uint64_t)mixd.feat[k] * mix_cost[k];
    return (uint32_t)(c > 0xFFFFFFFFu ? 0xFFFFFFFFu : c);
}

#include "mixsave.h"
#include "mixloop.h"
#include "mixpic.h"
#include "mixlink.h"

static inline int mix_pc(const Emu *e)
{
    return e->pc == 0x918 || e->pc == 0x990 || e->pc == 0xa98 || mixs_pc(e) || mixl_pc(e) || mixk_pc(e) || mixp_pc(e) || mixx_pc(e) || mixw_pc(e);
}

/* At the entry of one of the three: do it (a slice of it) natively. Returns 0 (interpret) if the code there is not ours.
 * `charge`: slices, and their time passes as a stall; 0: the whole call at once, its cycles left in mixd.feat (the PC test). */
static int mix_try_ex(Emu *e, int charge)
{
    if (mixp_pc(e)) return mixp_try(e, charge);     /* the picture helpers (mixpic.h) */
    if (mixx_pc(e)) {                       /* a linked game's picture, straight to the panel (mixlink.h) */
        if (!mixx_run(e, charge ? MIX_SLICE_PIX : 0xFFFFFFFFu)) return 0;
        mix_slice_ran = 1;
        if (charge) {
            const uint32_t cyc = mix_cycles();
            hle_charge(e, e->hle_pct ? (uint32_t)((uint64_t)cyc * e->hle_pct / 100) : cyc);
            e->hle_stalled = 1;
        }
        return 1;
    }
    if (mixw_pc(e)) {                       /* a linked game's wait (mixlink.h): all rounds but the last, or nothing */
        const uint32_t cyc = mixw_run(e);
        if (!cyc) return 0;
        if (charge) { hle_charge(e, cyc); e->hle_stalled = 1; }
        return 1;
    }
    if (mixs_pc(e)) {                       /* a flash save loop (mixsave.h) */
        if (!mixs_run(e, charge ? MIXS_SLICE : 0xFFFFFFFFu)) return 0;
        if (charge) {
            const uint32_t cyc = mixs_cycles();
            hle_charge(e, e->hle_pct ? (uint32_t)((uint64_t)cyc * e->hle_pct / 100) : cyc);
            e->hle_stalled = 1;
        }
        return 1;
    }
    if (mixk_pc(e)) {                       /* the key wait (mixloop.h): all rounds but the last, or nothing */
        const uint32_t n = mixk_run(e);
        if (!n) return 0;
        if (charge) { hle_charge(e, n * mixk_cost); e->hle_stalled = 1; }
        return 1;
    }
    if (mixl_pc(e)) {                       /* the nibble search (mixloop.h) */
        mixl_run(e);
        if (charge) { hle_charge(e, mixl_cycles()); e->hle_stalled = 1; }
        return 1;
    }
    if (!mixs.scanned) mixs_scan(e);
    if (!mixl.scanned) { mixl_scan(e); mixk_scan(e); mixp_scan(e); mixx_scan(e); mixw_scan(e); }
    const uint32_t y0 = e->r[6] & 0xFF, y1 = e->r[7] & 0xFF, x0 = e->r[8] & 0xFF, x1 = e->r[9] & 0xFF;
    memset(mixd.feat, 0, sizeof mixd.feat);
    if (!(mixjob.active && mixjob.pc == e->pc && mixjob.sp == e->sp && mixjob.y0 == y0 && mixjob.y1 == y1 &&
          mixjob.x0 == x0 && mixjob.x1 == x1)) {
        if (y1 == 0xFF || x1 == 0xFF || !mix_code_ok(e)) { mixjob.active = 0; mixd.refused++; return 0; }   /* a loop that never ends: leave it */
        mixjob.active = 1; mixjob.pc = e->pc; mixjob.sp = e->sp;
        mixp.ram = 0;                       /* the helpers in the RAM are looked at again with each redraw (mixpic.h) */
        mixjob.y0 = y0; mixjob.y1 = y1; mixjob.x0 = x0; mixjob.x1 = x1;
        mixjob.phase = 0; mixjob.y = y0; mixjob.idx = y0 * 128 + x0;
        mixjob.began = e->cycles;
        mixjob.quick = mixq_job_begins(e, y1 >= y0 && x1 >= x0 ? (y1 - y0 + 1) * (x1 - x0 + 1) : 0);
        if (e->pc == 0xa98) mix_shown_begun++;
        if (mixjob.quick) mixq.quick++; else mixq.plain++;
        if (e->pc != 0xa98) mixd.feat[MIXF_COMPOSE]++;
        if (y0 > y1) mixjob.phase = 1;
    } else if (!mixjob.quick && mixq_key_in_job(e)) mixjob.quick = 1;
    const uint32_t budget = charge ? MIX_SLICE_PIX : 0xFFFFFFFFu;
    int done = 0;
    mix_slice_ran = 1;
    if (mixjob.phase == 0) {
        if (!mix_load_sprites(e)) { mixjob.active = 0; return 0; }
        if (mix_compose_rows(e, budget)) {
            mixjob.phase = 1; mixjob.y = y0; mixjob.idx = y0 * 128 + x0;
            if (e->pc != 0xa98) done = 1;
            else {
                mixd.feat[MIXF_LCD]++;
                mix_panel_window(e);
                if (!(mem_read16(e, mixd.flags) & 2)) { mixd.feat[MIXF_LCDOFF]++; done = 1; }
                else if (y0 > y1) done = 1;
                else mixjob.phase = 2;
            }
        }
    } else if (mixjob.phase == 1) {         /* compose had no rows (y0 > y1) */
        if (e->pc != 0xa98) done = 1;
        else { mixd.feat[MIXF_LCD]++; mix_panel_window(e); if (!(mem_read16(e, mixd.flags) & 2)) mixd.feat[MIXF_LCDOFF]++; done = 1; }
    }
    if (!done && mixjob.phase == 2 && (!charge || mixd.feat[MIXF_CPIX] == 0))   /* a slice is compose or panel rows, not both */
        done = mix_panel_rows(e, budget);
    if (!charge && !done) return mix_try_ex(e, 0);   /* (does not happen: no budget) */
    uint32_t pay = 0;
    if (charge) {
        const uint32_t cyc = mix_cycles();
        pay = e->hle_pct ? (uint32_t)((uint64_t)cyc * e->hle_pct / 100) : cyc;
        if (mixjob.quick) {                 /* a key's redraw on a quiet screen: a fraction of its time (and see mix_try) */
            const uint32_t now = (uint32_t)((uint64_t)pay * MIXQ_PCT / 100);
            mixq.slice_toy = pay; mixq.slice_paid = now; mixq.topup = 1;
            pay = now;
        }
    }
    if (done) {
        mixjob.active = 0;
        mixd.calls++;
        e->pc = mem_read32(e, e->sp);   /* ret */
        e->sp += 4;
    }
    for (int k = 0; k < MIXF_N; k++) mixd.tot[k] += mixd.feat[k];
    if (charge) {
        hle_charge(e, pay);
        e->hle_stalled = 1;
    }
    return 1;
}
uint32_t (*mix_lag_cyc)(void);          /* the board: how far the game's clock is behind its own right now, in cycles (0: not behind) */
#ifdef ARDUINO
#include <esp_timer.h>
static uint32_t mix_us;                 /* board time spent in native drawing and saving */
static int IRAM_ATTR mix_try(Emu *e)
{
    const int64_t t0 = esp_timer_get_time();
    mixq.topup = 0;
    const int r = mix_try_ex(e, 1);
    const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    mix_us += us;
    /* A dropped redraw (the quiet-screen key rule) took MIXQ_PCT of the toy's time, but the board needs its own time to draw it:
     * 2.3 us a pixel, 76 ms for a whole screen. So such a slice takes the time the board took for it (30 cycles a microsecond),
     * never more than the toy's: with it the "back" beep was right again (user, board, 14 December).
     * (Tried after it and taken out: handing the game back all the time it is behind the board, at any point of its code. Every
     * A press then had the wrong tone: time may only pass here, at the drawing routine's entry, not in the middle of the game's
     * own work, such as between the writes that set a note up.) */
    if (mixq.topup) {
        mixq.topup = 0;
        uint32_t real = us > 100000u ? 3000000u : us * 30u;
        /* The board's time for a slice is more than this call: the loop around it (keys, the panel) takes 1.5 to 2.7 ms a slice
         * more, and through a whole-screen redraw the game's clock fell 90 ms behind the board's. The sound follows the game's
         * clock 40 ms behind and has to hold the note it is playing when that clock runs slow: a key's 23 ms beep was played for
         * 35 ms, up to 50 ("one long chime" at A from the room; the board's note log, 14 December: every stretched beep was one
         * the output had reached at its 40 ms). So a slice also takes what the game is behind by: here, at the routine's entry,
         * and never more than the toy's time for the slice. */
        if (mix_lag_cyc) { const uint32_t lag = mix_lag_cyc(); if (lag > real) real = lag; }
        if (real > mixq.slice_toy) real = mixq.slice_toy;
        if (real > mixq.slice_paid) hle_charge(e, real - mixq.slice_paid);
    }
    return r;
}
#else
static uint32_t mix_us;
static int IRAM_ATTR mix_try(Emu *e) { return mix_try_ex(e, 1); }
#endif

/* for the board's stats line: calls finished, composed + panel pixels, flash words saved, microseconds spent */
void mix_get_stats(uint32_t *calls, uint32_t *pix, uint32_t *words, uint32_t *us)
{
    *calls = mixd.calls; *pix = mixd.tot[MIXF_CPIX] + mixd.tot[MIXF_LPIX] + mixd.tot[MIXF_LFOG]; *words = mixs.words; *us = mix_us;
}
