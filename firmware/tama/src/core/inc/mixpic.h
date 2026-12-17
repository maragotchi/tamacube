/* The m!x's picture helpers, done natively (included by mixdraw.h).
 *
 * Before each redraw the m!x goes through every picture on the screen: it grows the area to redraw, builds the picture's colours
 * and looks for a marker colour. In the park that was 60 % of the game's own code, 12,000 to 35,000 instructions in one go. The
 * board interprets about 0.3 M a second, so the game fell 45 to 130 ms behind its clock and the sound, which follows that clock
 * 40 ms behind, held the note it was playing (measured on the board, 14 December).
 *
 * Written from what the helpers do, not from how: each runs whole, from its entry to its return. Their results in memory, the value
 * they return and the registers a call must keep are the game's own; the scratch registers stay as they were. The time they take
 * is worked out from what there was to do (mixp_cost) and passes as a stall, like every native routine's.
 *
 * A picture: width, height, number of colours, the colours' place in the table, 2 bytes, the colours (RGB565, high byte first),
 * then the pixels, two in a byte, the left one in the low half.
 * A sprite: +0 its picture, +4 x, +6 y, +8 width, +9 height, +0xa frame, +0xc first colour, +0xe flags, +0x10 first pixel. */

enum { MIXP_SWAP = 0x400, MIXP_NOTABLE = 0x80, MIXP_BOTHAXES = 0x4000, MIXP_BYTES = 0x8000 };  /* sprite flags; the low 3 bits: an effect */

/* The helpers: four in the game's RAM, which all six m!x ROMs load with the same code, and one in the ROM. */
enum { MIXP_AREA = 0x000, MIXP_SWAPPED = 0x162, MIXP_COLOUR = 0x2ac, MIXP_TABLES = 0x45e };
#define MIXP_RAM_LEN  0x55au
#define MIXP_RAM_SUM  0xa6ddb6a9u
#define MIXP_FIND_LEN 0x118u
#define MIXP_FIND_SUM 0x1f02ce6cu

/* What a call had to do; mixp_cost: the toy's cycles for each, fitted to the interpreter's */
enum {
    MIXPF_AREA,                                                                     /* the area: a call, */
    MIXPF_AREA_SOME, MIXPF_AREA_BOTH, MIXPF_LOW, MIXPF_LOW_ZERO, MIXPF_HIGH, MIXPF_HIGH_CUT, MIXPF_TALL,
    MIXPF_SWAP, MIXPF_SWAP_ASKED, MIXPF_SWAP_MARK, MIXPF_SWAP_LOOK, MIXPF_SWAP_SET, /* swapped colours */
    MIXPF_COLOUR, MIXPF_COLOUR_SWAP, MIXPF_COLOUR_OFF, MIXPF_EFFECT, MIXPF_GREY_A, MIXPF_GREY_B, MIXPF_GREY_C, MIXPF_FLAT, MIXPF_LIGHT, MIXPF_LIGHT_CUT,
    MIXPF_TABLES, MIXPF_NONE, MIXPF_ENTRY, MIXPF_SPLIT, MIXPF_BYTES, MIXPF_NIBBLES, /* the colour tables */
    MIXPF_FIND, MIXPF_FIND_COLOUR, MIXPF_FIND_HALF, MIXPF_FIND_ROW, MIXPF_FIND_BYTE, MIXPF_FOUND, MIXPF_FOUND_RIGHT, MIXPF_FOUND_NOT, MIXPF_TURN_X, MIXPF_TURN_Y,
    MIXPF_N
};
static const int16_t mixp_cost[MIXPF_N] = {
    [MIXPF_AREA] = 14, [MIXPF_AREA_SOME] = 81, [MIXPF_AREA_BOTH] = 82, [MIXPF_LOW] = 14, [MIXPF_LOW_ZERO] = 7,
    [MIXPF_HIGH] = 9, [MIXPF_HIGH_CUT] = 11, [MIXPF_TALL] = 1, [MIXPF_SWAP] = 30, [MIXPF_SWAP_ASKED] = 103,
    [MIXPF_SWAP_MARK] = 53, [MIXPF_SWAP_LOOK] = 47, [MIXPF_SWAP_SET] = 26, [MIXPF_COLOUR] = 59, [MIXPF_COLOUR_SWAP] = 24,
    [MIXPF_COLOUR_OFF] = 10, [MIXPF_EFFECT] = 24, [MIXPF_GREY_A] = 722, [MIXPF_GREY_B] = 650, [MIXPF_GREY_C] = 821,
    [MIXPF_FLAT] = 4, [MIXPF_LIGHT] = 48, [MIXPF_LIGHT_CUT] = 3, [MIXPF_TABLES] = 64, [MIXPF_NONE] = -19,
    [MIXPF_ENTRY] = 51, [MIXPF_SPLIT] = 40, [MIXPF_BYTES] = 0, [MIXPF_NIBBLES] = 83, [MIXPF_FIND] = 160,
    [MIXPF_FIND_COLOUR] = 74, [MIXPF_FIND_HALF] = 29, [MIXPF_FIND_ROW] = 120, [MIXPF_FIND_BYTE] = 133, [MIXPF_FOUND] = 124,
    [MIXPF_FOUND_RIGHT] = 20, [MIXPF_FOUND_NOT] = 35, [MIXPF_TURN_X] = 19, [MIXPF_TURN_Y] = 28,
};

static struct {
    uint32_t find;                          /* the ROM helper's entry; 1: not in this ROM */
    uint8_t ram;                            /* the RAM helpers: 0 not looked at yet, 1 ours, 2 something else */
    uint16_t since;                         /* calls since they were looked at */
    uint32_t area, panel, set, sets, marks, effects, tables;    /* where this ROM keeps things (mixp_look) */
    uint32_t calls, work;                   /* for the reports: calls, and the colours and bytes they went through */
    uint32_t did[MIXPF_N];
} mixp = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, {0}};

#define MIXP_DID(what) (mixp.did[MIXPF_##what]++)

static uint32_t mixp_be16(Emu *e, uint32_t a) { return (uint32_t)fr8(e, a) << 8 | fr8(e, a + 1); }
/* a colour of a picture, by number */
static uint32_t mixp_of(Emu *e, uint32_t pic, uint32_t k) { return mixp_be16(e, pic + 6 + 2 * k); }

/* ---- the area to redraw ---- */

/* The area is two boxes of four bytes: first row, last row, first column, last column. `at`: the pair to grow by from..from+size-1. */
static void mixp_grow(Emu *e, uint32_t at, int from, int size, int most)
{
    if (fr8(e, at) > from) {
        if (from < 0) MIXP_DID(LOW_ZERO); else MIXP_DID(LOW);
        fw8(e, at, (uint8_t)(from < 0 ? 0 : from));
    }
    const int last = (int16_t)(from + size - 1);
    if (fr8(e, at + 1) < last) {
        if (last > most) MIXP_DID(HIGH_CUT); else MIXP_DID(HIGH);
        fw8(e, at + 1, (uint8_t)(last > most ? most : last));
    }
}

static void mixp_area(Emu *e, uint32_t sprite)
{
    MIXP_DID(AREA);
    if (!fr32(e, sprite)) return;
    const int x = (int16_t)fr16(e, sprite + 4), y = (int16_t)fr16(e, sprite + 6), w = fr8(e, sprite + 8), h = fr8(e, sprite + 9);
    if (fr16(e, sprite + 0xe) & MIXP_BOTHAXES) {        /* the second box, 128 x 128 */
        MIXP_DID(AREA_BOTH);
        mixp_grow(e, mixp.area + 6, x, w, 127);
        mixp_grow(e, mixp.area + 4, y, h, 127);
    } else {                                            /* the first: from the top row on, and down to the status row unless that shows too */
        const int tall = (fr16(e, mixp.panel) & 2) != 0;
        MIXP_DID(AREA_SOME);
        if (tall) MIXP_DID(TALL);
        mixp_grow(e, mixp.area + 2, x, w, 127);
        fw8(e, mixp.area, 0);
        mixp_grow(e, mixp.area, y, h, tall ? 127 : 99);
    }
}

/* ---- one colour ---- */

/* A sprite with MIXP_SWAP wears another set's colours. Three marks stand for the colours of its picture's first pixels, and a colour
 * of the plain set becomes the one at the same place in the chosen set. */
static uint32_t mixp_swapped(Emu *e, uint32_t sprite, uint32_t colour)
{
    MIXP_DID(SWAP);
    colour &= 0xFFFF;
    if (!(fr16(e, sprite + 0xe) & MIXP_SWAP)) return colour;
    MIXP_DID(SWAP_ASKED);
    for (int k = 0; k < 3; k++) {
        if (colour != mixp_of(e, mixp.marks, 10 + k)) continue;
        MIXP_DID(SWAP_MARK);
        const uint32_t pic = fr32(e, sprite), two = fr8(e, pic + 6 + 2 * fr8(e, pic + 2) + (k ? 1 : 0));
        colour = mixp_of(e, pic, k == 1 ? two & 15 : two >> 4);
    }
    const int n = fr8(e, mixp.marks + 2);
    for (int k = 0; k < n; k++) {
        MIXP_DID(SWAP_LOOK);
        if (mixp_of(e, mixp.marks, (uint32_t)k) != colour) continue;
        MIXP_DID(SWAP_SET);
        return mixp_of(e, fr32(e, mixp.sets + 4 * fr8(e, mixp.set)), (uint32_t)k);
    }
    return colour;
}

static uint32_t mixp_565(uint32_t r, uint32_t g, uint32_t b) { return (r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3; }
static uint32_t mixp_light(uint32_t v, uint32_t more, uint32_t most)
{
    if (v + more <= most) return v + more;
    MIXP_DID(LIGHT_CUT);
    return most;
}

/* a grey with half the green and a quarter of the red; over 255 it runs into the green, as in the toy */
static uint32_t mixp_bluish(uint32_t v) { return v >> 3 | (v & 0xf8) << 2 | (v & 0xe0) << 6; }

/* A sprite's colour by number, as it is to be shown: swapped, then the sprite's effect. */
static uint32_t mixp_colour(Emu *e, uint32_t sprite, uint32_t number)
{
    MIXP_DID(COLOUR);
    const uint32_t flags = fr16(e, sprite + 0xe);
    uint32_t c = mixp_of(e, fr32(e, sprite), number);
    if (flags & MIXP_SWAP) {
        if (fr8(e, mixp.set) != 0xff) { MIXP_DID(COLOUR_SWAP); c = mixp_swapped(e, sprite, c); }
        else MIXP_DID(COLOUR_OFF);
    }
    const uint32_t r = c >> 8 & 0xf8, g = c >> 3 & 0xfc, b = c << 3 & 0xf8;
    if ((flags & 7) == 7) return c;
    MIXP_DID(EFFECT);
    switch (flags & 7) {
    case 1: MIXP_DID(GREY_A); return mixp_bluish((2 * b + 4 * g + r) / 7);
    case 2: {                                           /* grey */
        MIXP_DID(GREY_B);
        const uint32_t v = (b + 2 * g + r / 2) / 7;
        return mixp_565(v, v, v);
    }
    case 3: MIXP_DID(FLAT); return 0xc618;              /* light grey all over */
    case 5:                                             /* lighter */
        MIXP_DID(LIGHT);
        return mixp_565(mixp_light(r, 0x50, 0xf8), mixp_light(g, 0x80, 0xfc), mixp_light(b, 0x80, 0xf8));
    case 6: MIXP_DID(GREY_C); return mixp_bluish((b / 2 + 4 * g + 16 * r) / 7);
    default: return c;                                  /* 0 and 4: none */
    }
}

/* ---- a sprite's colours into the panel's tables ---- */

/* The compositor (mixdraw.h) looks colours up in three tables of 512, blue, green, red, as the panel takes them (6 bits, at the top
 * of a byte). The sprite's go in from `first` plus the picture's own place on; it is told where, and where its frame's pixels are. */
static void mixp_tables(Emu *e, uint32_t sprite, uint32_t pic, uint32_t first)
{
    MIXP_DID(TABLES);
    first &= 0xFFFF;
    if (!pic) { MIXP_DID(NONE); fw16(e, sprite + 0xc, (uint16_t)first); return; }
    first = (first + fr8(e, pic + 3)) & 0xFFFF;
    const uint32_t n = fr8(e, pic + 2);
    for (uint32_t k = 0; k < n; k++) {
        const uint32_t c = mixp_colour(e, sprite, k), at = mixp.tables + first + k;
        MIXP_DID(ENTRY);
        if (fr16(e, sprite + 0xe) & MIXP_NOTABLE) continue;
        MIXP_DID(SPLIT);
        const uint32_t r = c >> 11, g = c >> 5 & 63, b = c & 31;
        fw8(e, at, (uint8_t)(b << 3 | (b & 1) << 2));
        fw8(e, at + 0x200, (uint8_t)(g << 2));
        fw8(e, at + 0x400, (uint8_t)(r << 3 | (r & 1) << 2));
    }
    mixp.work += n;
    /* up to 16 colours: two pixels a byte; more: one */
    const uint32_t flags = fr16(e, sprite + 0xe), w = fr8(e, sprite + 8), h = fr8(e, sprite + 9), frame = fr8(e, sprite + 0xa);
    if (n > 16) MIXP_DID(BYTES); else MIXP_DID(NIBBLES);
    fw16(e, sprite + 0x10, (uint16_t)(2 * n + (n > 16 ? w : w / 2) * h * frame));
    fw16(e, sprite + 0xe, (uint16_t)(n > 16 ? flags | MIXP_BYTES : flags & ~(uint32_t)MIXP_BYTES));
    fw16(e, sprite + 0xc, (uint16_t)first);
}

/* ---- the first pixel of a colour ---- */

/* Looks in a picture of two pixels a byte, row by row, for the first pixel of the colour hi:lo. Found: 1, and its place, counted from
 * the other side when the sprite is drawn turned (`flags` 0x10: left to right, 0x20: upside down). */
static uint32_t mixp_find(Emu *e, uint32_t to_x, uint32_t to_y, uint32_t flags, uint32_t pic, uint32_t hi, uint32_t lo)
{
    MIXP_DID(FIND);
    const uint32_t w = fr8(e, pic), h = fr8(e, pic + 1), n = fr8(e, pic + 2), half = w / 2;
    uint32_t want = 0;
    for (; want < n; want++) {
        MIXP_DID(FIND_COLOUR);
        if (fr8(e, pic + 6 + 2 * want) != hi) continue;
        MIXP_DID(FIND_HALF);
        if (fr8(e, pic + 7 + 2 * want) == lo) break;
    }
    uint32_t at = pic + 6 + 2 * n;
    for (uint32_t y = 0; y < h; y++, at += half) {
        MIXP_DID(FIND_ROW);
        for (uint32_t x = 0; x < half; x++) {
            const uint32_t two = fr8(e, at + x);
            const int left = (two & 15) == want;
            if (!left && two >> 4 != want) continue;
            mixp.did[MIXPF_FIND_BYTE] += x;
            mixp.work += x;
            MIXP_DID(FOUND);
            if (!left) MIXP_DID(FOUND_RIGHT);
            if (flags & 0x20) MIXP_DID(TURN_Y);
            if (flags & 0x10) MIXP_DID(TURN_X);
            const uint32_t px = 2 * x + (left ? 0 : 1);
            fw16(e, to_y, (uint16_t)(flags & 0x20 ? h - 1 - y : y));
            fw16(e, to_x, (uint16_t)(flags & 0x10 ? w - px : px));
            return 1;
        }
        mixp.did[MIXPF_FIND_BYTE] += half;
        mixp.work += half;
    }
    MIXP_DID(FOUND_NOT);
    return 0;
}

/* ---- is it ours, and the calls ---- */

static uint32_t mixp_sum(uint32_t sum, uint32_t half) { return ((sum ^ (half & 0xFF)) * 16777619u ^ half >> 8) * 16777619u; }

/* The helper in the ROM: it has the nibble search of mixloop.h inside it, 0x78 from its start. */
static void mixp_scan(Emu *e)
{
    mixp.find = 1;
    if (mixl.head == 1) return;
    uint32_t sum = 2166136261u;
    for (uint32_t k = 0; k < MIXP_FIND_LEN; k += 2) sum = mixp_sum(sum, mem_read16(e, mixl.head - 0x78 + k));
    if (sum == MIXP_FIND_SUM) mixp.find = mixl.head - 0x78;
}

/* The helpers in the RAM: the same code in all six ROMs but for the constants it loads ("ext" words, 0xC000-0xDFFF, then "ld.w %rd,
 * number"). Those are left out of the sum, and the places this ROM keeps things at are read from seven of them. */
static int mixp_constant(const uint8_t *p, uint32_t at, uint32_t *value, uint32_t *words)
{
    uint32_t v = 0, n = 0, w = p[at] | (uint32_t)p[at + 1] << 8;
    for (; w >> 13 == 6 && n < 2; n++) { v = v << 13 | (w & 0x1FFF); w = p[at + 2 * n + 2] | (uint32_t)p[at + 2 * n + 3] << 8; }
    if (!n || w >> 10 != 0x1b) return 0;                /* (after one or two ext) */
    v = v << 6 | (w >> 4 & 63);
    *value = n == 1 ? (uint32_t)((int32_t)(v << 13) >> 13) : v;
    *words = n + 1;
    return 1;
}

static void mixp_look(Emu *e)
{
    const uint8_t *p = e->a0ram;
    uint32_t sum = 2166136261u, v, words;
    mixp.since = 0; mixp.ram = 2;
    if (e->dev.a0ram_base != 0 || e->dev.a0ram_size < MIXP_RAM_LEN + 8) return;
    for (uint32_t at = 0; at < MIXP_RAM_LEN; at += 2) {
        if (mixp_constant(p, at, &v, &words)) {
            at += 2 * (words - 1);
            sum = mixp_sum(sum, p[at] & 0x0F);          /* (the register it goes to) */
            continue;
        }
        sum = mixp_sum(sum, p[at] | (uint32_t)p[at + 1] << 8);
    }
    if (sum != MIXP_RAM_SUM) return;
    const struct { uint16_t at; uint32_t *to; } places[] = {{0x066, &mixp.area}, {0x06c, &mixp.panel}, {0x26e, &mixp.set}, {0x276, &mixp.sets},
                                                            {0x172, &mixp.marks}, {0x2fa, &mixp.effects}, {0x49c, &mixp.tables}};
    for (unsigned k = 0; k < sizeof places / sizeof *places; k++)
        if (!mixp_constant(p, places[k].at, places[k].to, &words)) return;
    /* which effect does what is a table in the ROM: it has to be the one mixp_colour knows */
    static const uint16_t effects[7] = {0x41a, 0x306, 0x324, 0x366, 0x41a, 0x36c, 0x3d4};
    for (uint32_t k = 0; k < 7; k++) if (mem_read32(e, mixp.effects + 4 * k) != effects[k]) return;
    mixp.ram = 1;
}

#ifdef MIXP_CHECK                           /* (a PC test program's own file: every call repeated by the interpreter and compared) */
int mixp_off;                               /* PC test: 1 = the interpreter runs the helpers */
#define MIXP_OFF mixp_off
#else
#define MIXP_OFF 0
#endif

static inline int mixp_pc(const Emu *e)
{
    const uint32_t pc = e->pc;
    if (pc == mixp.find) return !MIXP_OFF;
    return pc < MIXP_RAM_LEN && mixp.ram != 2 && !MIXP_OFF && (pc == MIXP_AREA || pc == MIXP_SWAPPED || pc == MIXP_COLOUR || pc == MIXP_TABLES);
}

/* At a helper's entry: the whole call, back at its caller. Returns 0 (interpret) if the code there is not ours. */
static int mixp_call(Emu *e, uint32_t *cycles)
{
    const uint32_t *r = e->r, pc = e->pc, sp = e->sp;
    if (pc != mixp.find && (mixp.ram != 1 || ++mixp.since >= 256)) {
        mixp_look(e);
        if (mixp.ram != 1) return 0;
    }
    memset(mixp.did, 0, sizeof mixp.did);
    uint32_t back = r[4];                   /* (the first two give nothing back) */
    if (pc == mixp.find) back = mixp_find(e, r[6], r[7], r[8], r[9], fr8(e, sp + 4), fr8(e, sp + 8));
    else if (pc == MIXP_AREA) mixp_area(e, r[6]);
    else if (pc == MIXP_TABLES) mixp_tables(e, r[6], r[7], r[8]);
    else back = pc == MIXP_SWAPPED ? mixp_swapped(e, r[6], r[7]) : mixp_colour(e, r[6], r[7]);
    e->r[4] = back;
    e->pc = fr32(e, sp);
    e->sp = sp + 4;
    uint32_t c = 0;
    for (int k = 0; k < MIXPF_N; k++) c += mixp.did[k] * (uint32_t)mixp_cost[k];
    *cycles = c;
    mixp.calls++;
    return 1;
}

#ifdef MIXP_CHECK
#include MIXP_CHECK
#endif

static int mixp_try(Emu *e, int charge)
{
    uint32_t cycles;
#ifdef MIXP_CHECK
    if (!mixp_checked(e, &cycles)) return 0;
#else
    if (!mixp_call(e, &cycles)) return 0;
#endif
    if (charge) { hle_charge(e, cycles); e->hle_stalled = 1; }
    else e->cycles += cycles;
    return 1;
}

void mix_pic_counts(uint32_t *calls, uint32_t *work) { *calls = mixp.calls; *work = mixp.work; }
