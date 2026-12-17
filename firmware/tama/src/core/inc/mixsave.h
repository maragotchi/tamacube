/* Native m!x flash save (hle 3, with mixdraw.h).
 *
 * When an egg hatches (and at other saves) the m!x copies about 128 KB of its flash a 16-bit word at a time: two loops in ROM
 * (the same code in all six versions once a table address and a call are masked) call a routine in RAM that programs one word
 * (reset, AA/55/A0, data, then polls until done; 0xef8 in Dream, 0x1154 in the 20th). Interpreted that is about 36
 * instructions a word, 4.7 M for one save: some 10 s of the board's time for 2 s of the toy's. Here the loops run natively from
 * their head, a slice of words at a time, writing to the flash model exactly what the original writes, and their time passes as
 * a stall (hle_charge), so the timers run on. The routine in RAM is compared byte for byte with the known one before each slice;
 * anything else is left to the interpreter. */
#pragma once

static const uint8_t mixs_prog_ref[0x94] = {
    0x03, 0x02, 0x60, 0x2e, 0x82, 0x2e, 0x71, 0xad, 0xff, 0xc3, 0xf1, 0x6b, 0x41, 0x19, 0x03, 0x6c, 0x64, 0x2c, 0x46, 0xad,
    0xff, 0xc3, 0xf6, 0x6b, 0x06, 0x19, 0x16, 0x2a, 0x3a, 0x19, 0x34, 0x2e, 0x38, 0x1f, 0x14, 0x6c, 0x03, 0xc0, 0x04, 0x6f,
    0x84, 0x38, 0x06, 0x2e, 0x55, 0x1d, 0x17, 0x2e, 0x02, 0xc0, 0x07, 0x6c, 0x15, 0x2e, 0x75, 0x32, 0x03, 0xc0, 0x08, 0x6f,
    0x01, 0xc0, 0x08, 0xdd, 0xf9, 0x6f, 0x04, 0x2c, 0x46, 0xad, 0x64, 0x2e, 0x74, 0x32, 0x45, 0x2a, 0x10, 0x1b, 0x64, 0x2e,
    0x04, 0x2c, 0x46, 0xad, 0x61, 0x2a, 0x1d, 0x19, 0x34, 0x2e, 0x13, 0x6c, 0x28, 0x38, 0x04, 0x6c, 0x95, 0x2e, 0x14, 0x60,
    0x54, 0x2a, 0xfe, 0x0e, 0x14, 0x1f, 0x34, 0x2e, 0x00, 0xc0, 0x04, 0x72, 0x04, 0x68, 0xe8, 0x18, 0x04, 0x2c, 0x02, 0xc0,
    0x04, 0x70, 0x45, 0x2a, 0xe3, 0x18, 0x23, 0x6c, 0x28, 0x38, 0x04, 0x6c, 0x95, 0x2e, 0x14, 0x60, 0x54, 0x2a, 0xff, 0x0f,
    0x14, 0x60, 0x34, 0x2e, 0x43, 0x02, 0x40, 0x06};
static const uint8_t mixs_fce_ref[0x1e] = {
    0x77, 0xad, 0x02, 0xc0, 0xa4, 0x6e, 0xaa, 0xca, 0x84, 0x38, 0x01, 0xc0, 0x54, 0x6d, 0x54, 0xc5, 0x84, 0x38, 0x02, 0xc0,
    0x04, 0x6e, 0xaa, 0xca, 0x84, 0x38, 0x67, 0x38, 0x40, 0x06};
#define MIXS_FCE_OFF (0xfce - 0xef8)        /* the routine calls its AA/55/A0 helper this far on */

/* the two loops: A copies flash to flash (head A+2), B copies with a window left out (head B); -1 = any byte */
static const int16_t mixs_loop_a[42] = {
    0x22, 0x8c, 0x04, 0x2e, 0x34, 0x22, 0x47, 0x2c, 0x16, 0x2e, -1, -1, -1, -1, -1, -1, 0x38, 0x2e, 0x04, 0x68, 0x0b, 0x1b,
    0x24, 0x2e, 0x20, 0x60, -1, -1, -1, -1, -1, -1, 0x54, 0x22, 0x44, 0x30, 0x40, 0x2a, 0xee, 0x15, 0x21, 0x60};
static const int16_t mixs_loop_b[68] = {
    0x05, 0x2e, 0x40, 0xc0, 0x00, 0xc0, 0x05, 0x60, 0x35, 0x2a, 0x06, 0x15, 0x34, 0x2e, 0x06, 0x50, 0x64, 0x22, 0x45, 0x2a,
    0x0e, 0x14, 0x06, 0x2e, 0x40, 0xc0, 0x00, 0xc0, 0x06, 0x60, 0x27, 0x2c, 0x40, 0xc0, 0x00, 0xc0, 0x08, 0x6c, -1, -1,
    -1, -1, -1, -1, 0x04, 0x68, 0x0b, 0x1a, 0x20, 0x60, 0x14, 0x2e, -1, -1, -1, -1, -1, -1, 0x54, 0x22, 0x44, 0x30, 0x40, 0x2a,
    0xe0, 0x15, 0x22, 0x60};

/* ... and C copies RAM to flash (head C), the everyday save of a record */
static const int16_t mixs_loop_c[28] = {
    0x17, 0x2c, 0x40, 0xc0, 0x00, 0xc0, 0x08, 0x6c, -1, -1, -1, -1, -1, -1, 0x06, 0x2e, 0x04, 0x68, 0x05, 0x1a, 0x20, 0x60,
    0x20, 0x2a, 0xf4, 0x15, 0x21, 0x60};

/* ... and D, the same copy as C with its failure exit a delayed branch (`jrne.d`, so r0 moves on even then): the big save at an
 * evolution to adult, a marriage and an egg (32,700 words interpreted, 52% of all instructions in the busiest second of the
 * adult evolution, 14 December; the board fell to 4-6% of real time there). In Dream it follows C by 0x3a bytes. */
static const int16_t mixs_loop_d[28] = {
    0x17, 0x2c, 0x40, 0xc0, 0x00, 0xc0, 0x08, 0x6c, -1, -1, -1, -1, -1, -1, 0x06, 0x2e, 0x04, 0x68, 0x05, 0x1b, 0x20, 0x60,
    0x20, 0x2a, 0xf4, 0x15, 0x21, 0x60};

enum { MIXS_ITER_A, MIXS_ITER_B, MIXS_SKIP, MIXS_FFFF, MIXS_SET, MIXS_PROG, MIXS_POLL, MIXS_FAIL, MIXS_ITER_C, MIXS_N };
/* cycles per path, from the interpreter's own counts (mixrun SAVEV): exact for the hatching save's four loops */
static const uint16_t mixs_cost[MIXS_N] = {
    [MIXS_ITER_A] = 44, [MIXS_ITER_B] = 106, [MIXS_FFFF] = 105, [MIXS_PROG] = 286,
    [MIXS_SET] = 125, [MIXS_ITER_C] = 5};                      /* SET (a word already written) is estimated: it never came up; FAIL never happens */

static struct {
    int scanned;
    uint32_t a, b, c, d;                    /* loop heads (1 = none) */
    uint32_t ta, tb;                        /* the end tables of A and B */
    uint32_t pa, pb, pc, pd;                /* the RAM routine each calls */
    uint32_t feat[MIXS_N], tot[MIXS_N];
    uint32_t slices, words, refused;
} mixs = {0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, {0}, {0}, 0, 0, 0};

#ifndef MIXS_LO
#define MIXS_LO 0x02100000u
#define MIXS_HI 0x02160000u
#endif

static int mixs_match(Emu *e, uint32_t a, const int16_t *p, int n)
{
    for (int k = 0; k < n; k++) if (p[k] >= 0 && mem_read8(e, a + k) != (uint8_t)p[k]) return 0;
    return 1;
}
static uint32_t mixs_imm32(Emu *e, uint32_t a)       /* ext; ext; ld.w %rd,imm6 */
{
    const uint32_t e1 = mem_read16(e, a) & 0x1FFF, e2 = mem_read16(e, a + 2) & 0x1FFF, l = (mem_read16(e, a + 4) >> 4) & 0x3F;
    return e1 << 19 | e2 << 6 | l;
}
static uint32_t mixs_call(Emu *e, uint32_t a)        /* ext; ext; call(.d) sign8: its target */
{
    const uint32_t e1 = mem_read16(e, a) & 0x1FFF, e2 = mem_read16(e, a + 2) & 0x1FFF, s8 = mem_read16(e, a + 4) & 0xFF;
    return a + 4 + ((e1 >> 3) << 22 | e2 << 9 | s8 << 1);
}

static void mixs_scan(Emu *e)
{
    mixs.scanned = 1;
    for (uint32_t a = MIXS_LO; a < MIXS_HI; a += 2) {
        const uint8_t c = mem_read8(e, a);
        if (c == 0x22 && mixs.a == 1 && mixs_match(e, a, mixs_loop_a, 42)) {
            mixs.a = a + 2; mixs.ta = mixs_imm32(e, a + 0x1a); mixs.pa = mixs_call(e, a + 0x0a);
        } else if (c == 0x05 && mixs.b == 1 && mixs_match(e, a, mixs_loop_b, 68)) {
            mixs.b = a; mixs.tb = mixs_imm32(e, a + 0x34); mixs.pb = mixs_call(e, a + 0x26);
        } else if (c == 0x17 && mixs.c == 1 && mixs_match(e, a, mixs_loop_c, 28)) {
            mixs.c = a; mixs.pc = mixs_call(e, a + 0x08);
        } else if (c == 0x17 && mixs.d == 1 && mixs_match(e, a, mixs_loop_d, 28)) {
            mixs.d = a; mixs.pd = mixs_call(e, a + 0x08);
        }
    }
}

static int mixs_prog_ok(Emu *e, uint32_t p)
{
    if (p >= e->dev.a0ram_size - 0x100) return 0;
    if (memcmp(e->a0ram + p, mixs_prog_ref, sizeof mixs_prog_ref)) return 0;
    return !memcmp(e->a0ram + p + MIXS_FCE_OFF, mixs_fce_ref, sizeof mixs_fce_ref);
}

/* The RAM routine: program `data` at `addr` (flash base `base`). Returns its r4 and leaves r5-r9 as it does. */
static uint32_t mixs_prog(Emu *e, uint32_t addr, uint32_t data, uint32_t base)
{
    uint32_t *f = mixs.feat;
    const uint32_t d = data & 0xFFFF;
    uint32_t r5 = e->r[5], r6 = addr, r7 = d, r8 = base, r9 = e->r[9];
    uint32_t res;
    if (d == 0xFFFF) { f[MIXS_FFFF]++; res = 0; goto out; }
    {
        const uint32_t old = mem_read16(e, addr);
        r6 = old;
        if (old != 0xFFFF) { f[MIXS_SET]++; res = old == d ? 0 : 1; goto out; }
    }
    f[MIXS_PROG]++;
    mem_write16(e, base, 0xF0);
    mem_write16(e, base + 0xAAA, 0xAA);
    mem_write16(e, base + 0x554, 0x55);
    mem_write16(e, base + 0xAAA, 0xA0);
    mem_write16(e, addr, d);
    r7 = 0x80; r5 = d & 0x80; r8 = 0xF0; r9 = 0xF423F;
    for (;;) {
        f[MIXS_POLL]++;
        uint32_t s = mem_read16(e, addr);
        r6 = s;
        if ((s & 0x80) == r5) {
            s = mem_read16(e, addr); r6 = s;
            if (s == d) { res = 0; goto out; }
            res = 1; break;
        }
        if (!(s & 0x20)) continue;
        if ((mem_read16(e, addr) & 0x80) == r5) continue;
        res = 2; break;
    }
    f[MIXS_FAIL]++;                         /* (the flash model never fails; kept as the original does it) */
    mem_write16(e, base, 0xF0);
    r5 = r9;
out:
    e->r[5] = r5; e->r[6] = r6; e->r[7] = r7; e->r[8] = r8; e->r[9] = r9;
    return res;
}

static inline int mixs_pc(const Emu *e) { return e->pc == mixs.a || e->pc == mixs.b || e->pc == mixs.c || e->pc == mixs.d; }

#ifndef MIXS_SLICE
#define MIXS_SLICE 2048                     /* words per slice */
#endif

static uint32_t mixs_cycles(void)
{
    uint64_t c = 0;
    for (int k = 0; k < MIXS_N; k++) c += (uint64_t)mixs.feat[k] * mixs_cost[k];
    return (uint32_t)(c > 0xFFFFFFFFu ? 0xFFFFFFFFu : c);
}

/* At a loop head: run up to `budget` words natively. Returns 0 to interpret. pc ends at the head (more to do) or the exit. */
static int mixs_run(Emu *e, uint32_t budget)
{
    uint32_t *r = e->r;
    const int isa = e->pc == mixs.a, isd = e->pc == mixs.d, isc = isd || e->pc == mixs.c;
    const uint32_t P = isa ? mixs.pa : isd ? mixs.pd : isc ? mixs.pc : mixs.pb;
    if (!mixs_prog_ok(e, P)) { mixs.refused++; return 0; }
    memset(mixs.feat, 0, sizeof mixs.feat);
    mixs.slices++;
    uint32_t n = 0;
    if (isc) {                              /* r0 destination, r1 source, r2 end */
        const uint32_t head = isd ? mixs.d : mixs.c, exit = head + 0x1c;
        for (;;) {
            mixs.feat[MIXS_ITER_C]++; n++;
            const uint32_t res = mixs_prog(e, r[0], mem_read16(e, r[1]), 0x2000000);
            r[4] = res;
            if (res) { if (isd) r[0] += 2; e->pc = exit; break; }   /* D: the add sits in the branch's delay slot */
            r[0] += 2;
            const int more = r[0] < r[2];
            r[1] += 2;
            if (!more) { e->pc = exit; break; }
            if (n >= budget) { e->pc = head; break; }
        }
    } else if (isa) {                       /* r0 offset, r1 destination, r2 index*4, r3 0x2000000 */
        const uint32_t exit = mixs.a + 0x28;
        for (;;) {
            mixs.feat[MIXS_ITER_A]++; n++;
            const uint32_t res = mixs_prog(e, r[1], mem_read16(e, r[0] + r[3]), r[3]);
            r[4] = res;
            if (res) { r[4] = r[2]; e->pc = exit; break; }
            r[0] += 2; r[5] = mixs.ta;
            r[4] = mem_read32(e, r[2] + mixs.ta);
            const int more = r[0] < r[4];
            r[1] += 2;
            if (!more) { e->pc = exit; break; }
            if (n >= budget) { e->pc = mixs.a; break; }
        }
    } else {                                /* r0 offset, r1 index*4, r2 source, r3 window start, [sp] window length */
        const uint32_t exit = mixs.b + 0x44;
        for (;;) {
            mixs.feat[MIXS_ITER_B]++; n++;
            const uint32_t a = r[0] + 0x2000000;
            r[5] = a;
            int prog = 1;
            if (a >= r[3]) {
                r[6] = mem_read32(e, e->sp); r[4] = r[3] + r[6];
                if (a < r[4]) { prog = 0; mixs.feat[MIXS_SKIP]++; }
            } else r[4] = r[3];
            if (prog) {
                const uint32_t res = mixs_prog(e, a, mem_read16(e, r[2]), 0x2000000);
                r[4] = res;
                if (res) { e->pc = exit; break; }
            }
            r[0] += 2; r[5] = mixs.tb;
            r[4] = mem_read32(e, r[1] + mixs.tb);
            const int more = r[0] < r[4];
            r[2] += 2;
            if (!more) { e->pc = exit; break; }
            if (n >= budget) { e->pc = mixs.b; break; }
        }
    }
    mixs.words += n;
    for (int k = 0; k < MIXS_N; k++) mixs.tot[k] += mixs.feat[k];
    return 1;
}
