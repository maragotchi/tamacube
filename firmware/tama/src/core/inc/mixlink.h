/* The m!x while it is linked to another toy (included by mixdraw.h): two pieces of the game's own code that the board was slow at,
 * done natively. Both only while the game has its infrared port in use (mix_ir_on), so a game that is not linking runs as before.
 *
 * A play date between two boards took 22 s where two toys take about 13 (28 December): the two games ran 16 M instructions for it and
 * the board interprets about 1 M a second. Where they went (PC profile, the 20th calls, Gift waits):
 *   - a linked game's screens are not composed into the frame buffer but sent to the panel pixel by pixel: a routine in the RAM calls
 *     the compositor's "colour at" (0x710, mixdraw.h) for each pixel and writes its three colour bytes. 6 M instructions on the waiting
 *     side, 1 M on the calling one;
 *   - the caller waits in a loop that counts to 65,535, four times: 1.6 M. */

/* ---- the picture straight to the panel ---------------------------------------------------------------------------------------------
 * RAM 0xcc0 (Dream, Melody, Sanrio, Spacy), 0xf14 (Gift), 0xf16 (the 20th): rows r6..r7, columns r8..r9. The same 0xd6 bytes in all six
 * but for the addresses it was linked with (the flip flag, the three colour tables) and how far back its call of 0x710 reaches; found by
 * a scan. It sets the panel's window as 0xa98 does, then for each pixel writes the three colour bytes of what 0x710 returns: no frame
 * buffer, no fog. Done the way mixdraw.h does its three routines: only if the code there is this code, write for write, a slice of
 * pixels at a time, and the time the original takes passes as a stall (the costs: MIXF_X* in mixdraw.h). */
static const uint8_t mixx_ref[0xd6] = {
    0x03, 0x02, 0x03, 0x84, 0x6b, 0xa5, 0x77, 0xa5, 0x17, 0x5c, 0x88, 0xa5, 0x28, 0x5c, 0x93, 0xa5, 0xbf, 0xc0, 0x44, 0x6d, 0x44, 0x24, 0x44, 0xa5,
    0x04, 0x68, 0x05, 0x19, 0x24, 0x6c, 0x04, 0x54, 0x04, 0x1f, 0x14, 0x6c, 0x04, 0x6c, 0x04, 0x54, 0x14, 0x54, 0x0c, 0xc0, 0x00, 0xc0, 0x06, 0x6c,
    0x00, 0xc0, 0xb4, 0x6e, 0x64, 0x38, 0x14, 0x44, 0xb5, 0x2e, 0x45, 0x22, 0x54, 0xa5, 0x0c, 0xc0, 0x00, 0xc0, 0x15, 0x6c, 0x54, 0x34, 0x07, 0x6c,
    0x57, 0x34, 0x14, 0x44, 0x18, 0x50, 0x48, 0x22, 0x84, 0xa5, 0x54, 0x34, 0x00, 0xc0, 0xa4, 0x6e, 0x64, 0x38, 0x04, 0x44, 0x28, 0x50, 0x48, 0x22,
    0x84, 0xa5, 0x54, 0x34, 0x57, 0x34, 0x04, 0x44, 0x37, 0x2e, 0x47, 0x22, 0x74, 0xa5, 0x54, 0x34, 0x00, 0xc0, 0xc4, 0x6e, 0x64, 0x34, 0x18, 0x50,
    0x8b, 0x2a, 0x2b, 0x11, 0xb2, 0x2e, 0x20, 0x50, 0x30, 0x2a, 0x22, 0x11, 0x24, 0x2e, 0x0c, 0xc0, 0x00, 0xc0, 0x11, 0x6c, 0x06, 0x2e, 0xfb, 0xdf,
    0xb5, 0x1d, 0x27, 0x2e, 0x44, 0xad, 0x45, 0x2e, 0x9e, 0xc0, 0x06, 0x6f, 0x65, 0x22, 0x55, 0x24, 0x15, 0x34, 0x45, 0x2e, 0xa6, 0xc0, 0x07, 0x6f,
    0x75, 0x22, 0x55, 0x24, 0x15, 0x34, 0xae, 0xc0, 0x08, 0x6f, 0x84, 0x22, 0x44, 0x24, 0x14, 0x34, 0x04, 0x2e, 0x14, 0x60, 0x40, 0xa5, 0x30, 0x2a,
    0xe7, 0x17, 0x06, 0x2e, 0x24, 0x2e, 0x14, 0x60, 0x42, 0xa5, 0x14, 0x50, 0x42, 0x2a, 0xd8, 0x16, 0x03, 0x80, 0x43, 0x02, 0x40, 0x06
};
enum { MIXX_FLIP = 0x10, MIXX_CALL = 0x8e, MIXX_PALR = 0x98, MIXX_PALG = 0xa4, MIXX_PALB = 0xae };   /* an "ext" and the instruction it belongs to */

static struct {
    uint32_t head;                      /* 1: not in this game's RAM */
    uint8_t active, off;
    uint32_t sp, y0, y1, x0, x1, y;     /* the call in hand, and its next row */
    uint32_t calls, pix;                /* for the board's report */
} mixx = {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

#ifdef MIXX_CHECK                           /* (a PC test program's own file: every call repeated by the interpreter and compared) */
static void mixx_check(Emu *e);
static void mixw_check(Emu *e);
#endif

static int mixx_is(Emu *e, uint32_t head)
{
    if (e->dev.a0ram_base != 0 || head + sizeof mixx_ref > e->dev.a0ram_size) return 0;
    const uint8_t *p = e->a0ram + head;
    for (uint32_t k = 0; k < sizeof mixx_ref; k++) {
        if (k == MIXX_FLIP || k == MIXX_CALL || k == MIXX_PALR || k == MIXX_PALG || k == MIXX_PALB) {
            const uint32_t w = p[k + 2] | (uint32_t)p[k + 3] << 8, ref = mixx_ref[k + 2] | (uint32_t)mixx_ref[k + 3] << 8;
            if ((p[k + 1] >> 5) != 6) return 0;
            if (k == MIXX_CALL ? (w >> 8) != (ref >> 8) : (w & ~0x3F0u) != (ref & ~0x3F0u)) return 0;
            k += 3;
            continue;
        }
        if (p[k] != mixx_ref[k]) return 0;
    }
    const uint32_t disp = ((p[MIXX_CALL] | (uint32_t)p[MIXX_CALL + 1] << 8) & 0x1FFF) << 8 | p[MIXX_CALL + 2];
    if (head + MIXX_CALL + 2 + 2 * (uint32_t)((int32_t)(disp << 11) >> 11) != 0x710) return 0;    /* its call is of 0x710 */
    if (!mix_code_ok(e)) return 0;                      /* ... which is the compositor's, and where that keeps things (mixd) */
    return mix_site_value(e, head + MIXX_FLIP) == mixd.flip && mix_site_value(e, head + MIXX_PALR) == mixd.palr &&
           mix_site_value(e, head + MIXX_PALG) == mixd.palg && mix_site_value(e, head + MIXX_PALB) == mixd.palb;
}

static void mixx_scan(Emu *e)
{
    mixx.head = 1;
    for (uint32_t a = 0xc24; a < 0x1400; a += 2)
        if (mixx_is(e, a)) { mixx.head = a; return; }
}

static inline int mixx_pc(const Emu *e) { return e->pc == mixx.head; }

/* At its entry: the call, or its next `budget` pixels. 0: interpret (not ours, or no link). What it had to do is left in mixd.feat. */
static int mixx_run(Emu *e, uint32_t budget)
{
    const uint32_t y0 = e->r[6] & 0xFF, y1 = e->r[7] & 0xFF, x0 = e->r[8] & 0xFF, x1 = e->r[9] & 0xFF;
    const uint32_t C = e->dev.lcd_cmd_addr, D = e->dev.lcd_data_addr;
    uint32_t *f = mixd.feat, n = 0;
    memset(mixd.feat, 0, sizeof mixd.feat);
    const int again = mixx.active && mixx.sp == e->sp && mixx.y0 == y0 && mixx.y1 == y1 && mixx.x0 == x0 && mixx.x1 == x1;
    if (!again) {
        mixx.active = 0;
        /* (a last row or column of 0xFF: the original never ends) */
        if (mixx.off || !mix_ir_on(e) || y1 == 0xFF || x1 == 0xFF || !mixx_is(e, mixx.head)) return 0;
    }
    if (!mix_load_sprites(e)) { mixx.active = 0; return 0; }
    uint32_t y = mixx.y;
    if (!again) {
#ifdef MIXX_CHECK
        mixx_check(e);
#endif
        const int flip = mem_read8(e, mixd.flip) != 0;
        const uint32_t co = flip ? 2 : 0, ro = flip ? 1 : 0;
        mem_write16(e, C, 0x2b);
        mem_write8(e, D, (uint8_t)(y0 + ro)); mem_write8(e, D, 0); mem_write8(e, D, (uint8_t)(y1 + ro));
        mem_write16(e, C, 0x2a);
        mem_write8(e, D, (uint8_t)(x0 + co)); mem_write8(e, D, 0); mem_write8(e, D, (uint8_t)(x1 + co));
        mem_write8(e, C, 0x2c);
        f[MIXF_XCALL]++;
        mixx.calls++;
        mixx.active = 1; mixx.sp = e->sp; mixx.y0 = y0; mixx.y1 = y1; mixx.x0 = x0; mixx.x1 = x1;
        y = y0;
    }
    if (y0 <= y1) {
        for (;;) {
            if (x0 <= x1) {
                f[MIXF_XROW]++;
                for (uint32_t x = x0;; ) {
                    const uint32_t v = mix_pixel16(e, x, y) & 0xFFFF;
                    mem_write8(e, D, mix_rd8(e, mixd.palr + v)); mem_write8(e, D, mix_rd8(e, mixd.palg + v)); mem_write8(e, D, mix_rd8(e, mixd.palb + v));
                    f[MIXF_XPIX]++; n++;
                    x = (x + 1) & 0xFF;
                    if (x > x1) break;
                }
            } else f[MIXF_XROWSKIP]++;
            y = (y + 1) & 0xFF;
            if (y > y1) break;
            if (n >= budget) { mixx.y = y; mixx.pix += n; return 1; }
        }
    }
    mixx.active = 0; mixx.pix += n;
    e->pc = mem_read32(e, e->sp);       /* ret */
    e->sp += 4;
    return 1;
}

/* ---- the caller's wait -------------------------------------------------------------------------------------------------------------
 * A routine of the link code (0x213fa3c in the 20th; the same 0x1a bytes once in each of the six ROMs, found by a scan): r5 counts from
 * 0 to 0xffff and each round reads the half word at 0x301146 and does nothing with it; then it goes on to a call. 393,000 instructions,
 * 22 ms on the toy and about half a second on the board, four times at the start of a call. At its first instruction every round but
 * the last passes as a stall; the last one is interpreted, so the way out is the game's own. */
static const uint8_t mixw_ref[0x1a] = {0x05, 0x6c, 0x06, 0xc0, 0x45, 0xc0, 0x67, 0x6c, 0xff, 0xc3, 0xe6, 0x6f, 0x74, 0x2c,
                                       0x14, 0x68, 0x02, 0x1a, 0x00, 0x00, 0x15, 0x60, 0x65, 0x2a, 0xfa, 0x0e};
#define MIXW_ROUNDS 0xfffeu
/* cycles, from the interpreter with the board's m!x timing (28 December, 8 calls): 1,900,538 for a whole wait = 24 for the three
 * instructions before the loop + 29 a round. The word was never 1; that round has a branch not taken and a nop more: 31, estimated. */
#define MIXW_COST_OTHER 29
#define MIXW_COST_ONE 31
#define MIXW_COST_HEAD 24
static const uint8_t mixw_cost[2] = {MIXW_COST_OTHER, MIXW_COST_ONE};      /* cycles a round: the half word is not 1 / is 1 */
static struct { uint32_t head; uint8_t off; uint32_t calls; } mixw = {1, 0, 0};

static void mixw_scan(Emu *e)
{
    mixw.head = 1;
    for (uint32_t a = 0x02100000u; a < 0x02160000u; a += 2)
        if (mem_read8(e, a) == mixw_ref[0] && mem_read8(e, a + 1) == mixw_ref[1]) {
            int k = 2;
            while (k < (int)sizeof mixw_ref && mem_read8(e, a + k) == mixw_ref[k]) k++;
            if (k == (int)sizeof mixw_ref) { mixw.head = a; return; }
        }
}

static inline int mixw_pc(const Emu *e) { return e->pc == mixw.head; }

/* At its first instruction: the cycles that pass. 0: interpret (no link). */
static uint32_t mixw_run(Emu *e)
{
    if (mixw.off || !mix_ir_on(e)) return 0;
#ifdef MIXX_CHECK
    mixw_check(e);
#endif
    const uint32_t v = mem_read16(e, 0x301146);
    e->r[4] = v; e->r[5] = MIXW_ROUNDS; e->r[6] = 0xfffe; e->r[7] = 0x301146;
    e->pc = mixw.head + 0xc;            /* the round's first instruction */
    mixw.calls++;
    return MIXW_ROUNDS * mixw_cost[v == 1] + MIXW_COST_HEAD;
}

void mix_link_native(int on) { mixx.off = mixw.off = (uint8_t)!on; }   /* the PC tests: on / off */
/* for the board's report: pictures sent natively, their pixels, waits passed */
void mix_link_stats(uint32_t *pictures, uint32_t *pix, uint32_t *waits) { *pictures = mixx.calls; *pix = mixx.pix; *waits = mixw.calls; }
