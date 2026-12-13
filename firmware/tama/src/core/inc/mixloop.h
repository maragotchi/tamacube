/* The m!x's nibble search, done natively (included by mixdraw.h).
 *
 * Once awake, about half of what the board still interpreted was one inner loop (0x2122bf0 in Dream): it looks along a row of a
 * table of packed 4-bit values for the one in r10 and leaves with its index in r0 (r7 = 1), or runs off the row's end (r7 as it
 * was). The same 0x44 bytes are in all six m!x ROMs, found by a scan. Native, it leaves every register as the loop does (r0, r4,
 * r5, r7, r11, r12, alr, ahr) and stops at the loop's exit; its cycles pass as a stall. Checked against the interpreter with
 * mixrun LOOPV=1 (2026-12-13). */
static const uint8_t mixl_ref[0x44] = {
    0x14, 0x88, 0x64, 0xaa, 0x24, 0xa4, 0xd5, 0x2e, 0xe5, 0x22, 0xc5, 0x22, 0x45, 0x22, 0x04, 0xc0, 0x55, 0x24,
    0x54, 0x2e, 0xf4, 0x70, 0xa4, 0x2a, 0x04, 0x1b, 0xc4, 0x2e, 0x09, 0x1f, 0x14, 0x8c, 0x54, 0x2e, 0x44, 0x88,
    0xa4, 0x2a, 0x07, 0x1b, 0xc4, 0x2e, 0x14, 0x8c, 0x14, 0x60, 0x40, 0xa9, 0x0a, 0x1f, 0x17, 0x6c, 0x14, 0x60,
    0x4c, 0xa9, 0x9b, 0x24, 0xb4, 0x2e, 0x14, 0x88, 0x4c, 0x2a, 0xe0, 0x0d, 0xb4, 0x2e};

enum { MIXL_MISS, MIXL_LOW, MIXL_HIGH, MIXL_END, MIXL_N };
/* cycles: MISS per byte passed over (exact: 133 on 7,500 calls, the TM model, nothing extra at END); LOW / HIGH (found) never
 * came up on the PC, so they are MISS scaled by instruction count (16 and 23 of its 26) */
static const uint16_t mixl_cost[MIXL_N] = {[MIXL_MISS] = 133, [MIXL_LOW] = 82, [MIXL_HIGH] = 118, [MIXL_END] = 0};

static struct {
    int scanned;
    uint32_t head;                          /* 1 = not found */
    uint32_t feat[MIXL_N];
    uint32_t calls, pairs;
} mixl = {0, 1, {0}, 0, 0};

static void mixl_scan(Emu *e)
{
    mixl.scanned = 1;
    for (uint32_t a = 0x02100000u; a < 0x02160000u; a += 2)
        if (mem_read8(e, a) == mixl_ref[0] && mem_read8(e, a + 1) == mixl_ref[1]) {
            int k = 2;
            while (k < (int)sizeof mixl_ref && mem_read8(e, a + k) == mixl_ref[k]) k++;
            if (k == (int)sizeof mixl_ref) { mixl.head = a; return; }
        }
}

static inline int mixl_pc(const Emu *e) { return e->pc == mixl.head; }

static uint32_t mixl_cycles(void)
{
    uint32_t c = 0;
    for (int k = 0; k < MIXL_N; k++) c += mixl.feat[k] * mixl_cost[k];
    return c;
}

/* At the head: run the loop to its exit. */
static void mixl_run(Emu *e)
{
    uint32_t *r = e->r;
    memset(mixl.feat, 0, sizeof mixl.feat);
    mixl.calls++;
    const uint32_t exit = mixl.head + 0x44;
    for (;;) {
        const uint32_t half = r[11] >> 1;
        const int64_t p = (int64_t)(int32_t)half * (int32_t)r[6];     /* mlt.w: signed, 64 bits into ahr:alr */
        e->alr = (uint32_t)p; e->ahr = (uint32_t)((uint64_t)p >> 32);
        r[4] = e->alr;
        r[5] = mem_read8(e, r[13] + r[14] + r[12] + r[4] + 4);
        if ((r[5] & 15) == r[10]) {
            r[4] = r[12] << 1; r[0] = (uint32_t)(int32_t)(int16_t)r[4]; r[7] = 1;
            mixl.feat[MIXL_LOW]++; break;
        }
        if ((r[5] >> 4) == r[10]) {
            r[4] = (r[12] << 1) + 1; r[0] = (uint32_t)(int32_t)(int16_t)r[4]; r[7] = 1;
            mixl.feat[MIXL_HIGH]++; break;
        }
        mixl.feat[MIXL_MISS]++;
        r[12] = (uint32_t)(int32_t)(int16_t)(r[12] + 1);
        r[11] = mem_read8(e, r[9]);
        r[4] = r[11];
        if (!((int32_t)r[12] < (int32_t)(r[11] >> 1))) { mixl.feat[MIXL_END]++; break; }
    }
    mixl.pairs += mixl.feat[MIXL_MISS];
    e->pc = exit;
}

/* The m!x's key waits (0x2128582 / 0x212865e / 0x212873c in Dream: one per key bit 0, 1, 2; all six ROMs have the three, found
 * with the call and branch offsets masked): each reads the keys through a small helper and counts [r0] up to 0x600 unless its key bit comes on, about 1,500 rounds of 25 instructions each time a menu
 * waits (half of everything the board interpreted in the menus, 2026-12-13). With no key down, every round but the last is
 * skipped: the counter, the helper's stack bytes and r4-r6 are left as those rounds leave them, and the last round runs
 * interpreted so the exit (flags, the jump) is the game's own. A key down: nothing done. */
static const int16_t mixk_loop[0x18] = {-1, 0xc0, -1, 0x1c, -1, 0x70, 0x04, 0x68, -1, 0x1a, 0x04, 0x2c,
                                         0x14, 0x60, 0x04, 0x38, 0x04, 0x2c, 0x17, 0xc0, 0xf4, 0x6b, 0xf5, 0x16};
static const uint8_t mixk_helper[0x3c] = {
    0x01, 0x84, 0x06, 0xc0, 0x0c, 0xc0, 0x64, 0x6c, 0x45, 0x24, 0x35, 0x8c, 0x01, 0xc0, 0x05, 0x70, 0x06, 0xc0, 0x0c, 0xc0,
    0x26, 0x6c, 0x64, 0x24, 0x24, 0x88, 0x44, 0x70, 0x45, 0x36, 0x64, 0x24, 0x24, 0x88, 0x24, 0x70, 0x45, 0x36, 0x64, 0x24,
    0x24, 0x88, 0x14, 0x70, 0x45, 0x36, 0xfe, 0xdf, 0x05, 0x74, 0x05, 0x54, 0x04, 0x44, 0x44, 0xa5, 0x01, 0x80, 0x40, 0x06};
static uint16_t mixk_cost = 197;            /* cycles per round: exact, the interpreter (TM model) on 53 waits of 1,535 rounds */
static struct { uint32_t head[3], helper; uint8_t bit[3]; uint32_t calls, rounds; } mixk = {{1, 1, 1}, 0, {0}, 0, 0};

static void mixk_scan(Emu *e)
{
    for (uint32_t a = 0x02100000u; a < 0x02160000u; a += 2) {
        const uint8_t andop = mem_read8(e, a + 4), x = mem_read8(e, a);
        if (mem_read8(e, a + 5) != 0x70 || (andop != 0x14 && andop != 0x24 && andop != 0x44) || x > 1) continue;
        int k = 0;
        while (k < 0x18 && (mixk_loop[k] < 0 || mem_read8(e, a + k) == (uint8_t)mixk_loop[k])) k++;
        if (k < 0x18) continue;
        const uint32_t h = a + 2 + 2 * ((uint32_t)x << 8 | mem_read8(e, a + 2));   /* ext 0 or 1; call sign8: forward */
        int same = 1;
        for (int j = 0; j < (int)sizeof mixk_helper && same; j++) same = mem_read8(e, h + j) == mixk_helper[j];
        const int slot = andop == 0x14 ? 0 : andop == 0x24 ? 1 : 2;
        if (same && mixk.head[slot] == 1) { mixk.head[slot] = a; mixk.bit[slot] = (uint8_t)(andop >> 4); mixk.helper = h; }
    }
}

static inline int mixk_pc(const Emu *e) { return e->pc == mixk.head[0] || e->pc == mixk.head[1] || e->pc == mixk.head[2]; }

/* the helper's key byte, as it computes it */
static uint32_t mixk_keys(Emu *e)
{
    uint32_t r5 = ((uint32_t)mem_read8(e, 0x300306) << 3) & 0x40;
    const uint32_t p = mem_read8(e, 0x300302);
    r5 |= (p >> 2) & 4; r5 |= (p >> 2) & 2; r5 |= (p >> 2) & 1;
    return r5 ^ 0xffffff80u;
}

/* At the head: skip rounds. Returns the rounds skipped (0 = interpret). */
static uint32_t mixk_run(Emu *e)
{
    if (!mixk_cost) return 0;
    const uint32_t r0 = e->r[0];
    /* the counter: Dream's is in the main RAM (0x396e), Spacy's in the second (0x84112): both, nothing else */
    if (!(r0 < e->dev.a0ram_size - 1 || (r0 - e->dev.dstram_base < e->dev.dstram_size - 1))) return 0;
    const uint32_t keys = mixk_keys(e);
    const int slot = e->pc == mixk.head[0] ? 0 : e->pc == mixk.head[1] ? 1 : 2;
    if (keys & mixk.bit[slot]) return 0;
    const uint32_t c = mem_read16(e, r0);
    if (c >= 0x5ff) return 0;
    const uint32_t n = 0x5ff - c;               /* rounds that loop back; the last one (to 0x600) is left */
    mem_write16(e, r0, (uint16_t)(c + n));
    mem_write32(e, e->sp - 4, e->pc + 4);   /* the call's return address, and the helper's byte below it */
    mem_write8(e, e->sp - 8, (uint8_t)keys);    /* sub %sp,1 is one word on the C33 */
    e->r[4] = c + n; e->r[5] = keys; e->r[6] = 0x300302;
    mixk.calls++; mixk.rounds += n;
    return n;
}
