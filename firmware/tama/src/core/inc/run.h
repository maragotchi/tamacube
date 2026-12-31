/* The S1C33 interpreter's fast loop.
 *
 * Until 24 December every instruction went through cpu_step on its own: the hooks, the interrupt check, the native routines' address check,
 * the address map, the fetch and a chain of compares for the decoding, about 850 cycles of the board's CPU for each instruction of the game
 * with everything around it (measured on the P's "TAMA iDL, CONNECT...", which ran at 0.38 of real time for 0.15 million instructions a
 * second). cpu_run stays in one loop instead until something outside has to look: the next peripheral tick, an interrupt that can be taken,
 * a halt, or an address on the watch list (native routines, skipped wait loops, the idle detector's candidate). What an instruction does is
 * unchanged, cycle for cycle; the instructions that hardly ever run still go through exec_insn (cpu.h).
 *
 * The caller (app/emulation.cpp) does what it always did at a watched address, with cpu_step for the instruction there.
 */
#ifndef RUN33_H
#define RUN33_H

#ifdef ESP_PLATFORM
#define RUN_TABLE DRAM_ATTR
#else
#define RUN_TABLE
#endif

/* ---- the watch list: addresses at which cpu_run stops before the instruction there ------------------------------------------------------
 * One bit per (address / 2) % 4096 tells most instructions apart; the few that share a bit are looked up in the table. Bit 0 always counts
 * as set, and so do the three after the code window's end: the loop only looks at its window after a jump and there. */
#define WATCH_BITS  4096u
#define WATCH_SLOTS 512u                              /* twice the most that are ever listed: the 4U has 132 delay loops */
#define WATCH_NONE  1u                                /* an address no code runs from */
static uint32_t watch_bits[WATCH_BITS / 32], watch_fixed[WATCH_BITS / 32];
static uint32_t watch_table[WATCH_SLOTS], watch_cand = WATCH_NONE;
int cpu_watch_count;

static struct {
    const uint8_t *win;                               /* host address of the code at guest address 0: win + pc */
    uint32_t lo, len, fetch;                          /* ... valid for lo <= pc < lo + len; cycles per halfword fetched there */
    uint32_t guard_lo, guard_len, guard_sp;           /* the run also ends outside this range, and once sp is above guard_sp */
} run33 = {0, 1, 0, 1, 0, 0xFFFFFFFFu, 0xFFFFFFFFu};

/* The game's RAM is at guest address 0 in every one of these toys, 32 KB: any access that starts below this is inside it. */
#define RUN_RAM 0x7FFDu

static inline uint32_t watch_index(uint32_t pc) { return (pc >> 1) & (WATCH_BITS - 1); }
static inline uint32_t watch_slot(uint32_t pc) { return (pc >> 1 ^ pc >> 9) & (WATCH_SLOTS - 1); }

void cpu_watch_clear(void)
{
    cpu_blocks_drop();                                /* a block never runs over a listed address */
    memset(watch_fixed, 0, sizeof watch_fixed);
    watch_fixed[0] = 1;
    memcpy(watch_bits, watch_fixed, sizeof watch_bits);
    for (uint32_t i = 0; i < WATCH_SLOTS; i++) watch_table[i] = WATCH_NONE;
    watch_cand = WATCH_NONE; cpu_watch_count = 0;
    run33.len = 0;                                    /* the window sets its end's bit again */
}

void cpu_watch_add(uint32_t pc)
{
    if (pc == WATCH_NONE || cpu_watch_count >= (int)WATCH_SLOTS / 2) return;
    uint32_t s = watch_slot(pc);
    while (watch_table[s] != WATCH_NONE) { if (watch_table[s] == pc) return; s = (s + 1) & (WATCH_SLOTS - 1); }
    watch_table[s] = pc; cpu_watch_count++;
    cpu_blocks_drop();
    const uint32_t i = watch_index(pc);
    watch_fixed[i / 32] |= 1u << (i & 31);
    watch_bits[i / 32] |= 1u << (i & 31);
}

/* The idle detector's candidate, which changes all the time: it has a place of its own. WATCH_NONE (1): none. */
void IRAM_ATTR cpu_watch_candidate(uint32_t pc)
{
    if (pc == watch_cand) return;
    if (watch_cand != WATCH_NONE) { const uint32_t w = watch_index(watch_cand) / 32; watch_bits[w] = watch_fixed[w]; }
    watch_cand = pc;
    if (pc != WATCH_NONE) { const uint32_t i = watch_index(pc); watch_bits[i / 32] |= 1u << (i & 31); }
}

static __attribute__((noinline)) int IRAM_ATTR watch_listed(uint32_t pc)
{
    if (pc == watch_cand) return 1;
    for (uint32_t s = watch_slot(pc); watch_table[s] != WATCH_NONE; s = (s + 1) & (WATCH_SLOTS - 1)) if (watch_table[s] == pc) return 1;
    return 0;
}

int IRAM_ATTR cpu_watched(uint32_t pc)
{
    const uint32_t i = watch_index(pc);
    return (watch_bits[i / 32] >> (i & 31) & 1) && watch_listed(pc);
}

/* The run also ends when the code leaves [lo, lo + len) or its stack pointer rises above sp (core/nfcspin.h wants to know). */
void IRAM_ATTR cpu_guard(uint32_t lo, uint32_t len, uint32_t sp)
{
    run33.guard_sp = sp;
    if (run33.guard_lo == lo && run33.guard_len == len) return;
    run33.guard_lo = lo; run33.guard_len = len; run33.len = 0;
}

/* Where the native routines start (hle.h, hle_pc.h, mixdraw.h): cpu_step has to run the instruction there. Some are only found while the
 * game runs: when cpu_watch_native_key changes, the list has to be made again. */
uint32_t cpu_watch_native_key(const Emu *e)
{
    if (e->hle == 3) return 3u + mixs.a * 3u + mixs.b * 5u + mixs.c * 7u + mixs.d * 11u + mixl.head * 13u + mixk.head[0] * 17u + mixk.head[1] * 19u +
                            mixk.head[2] * 23u + mixp.find * 29u + mixx.head * 31u + mixw.head * 37u;
    return e->hle == 2 ? 2u + hlepc_div_pc : e->hle ? 1u + (hle_layout ? hle_layout->cs : 0) : 0;
}

void cpu_watch_native(const Emu *e)
{
    if (e->hle == 1) {
        if (hle_layout) {
            const HleLayout *l = hle_layout;
            const uint32_t at[6] = {l->h, l->g, l->f2, l->f1, l->f3, l->f4};
            for (int i = 0; i < 6; i++) cpu_watch_add(at[i] + l->cs);
        } else {
            static const uint32_t at[6] = {HLE_G_PC, HLE_H_PC, HLE_F2_PC, HLE_F3_PC, HLE_F1_PC, HLE_F4_PC};
            for (int i = 0; i < 6; i++) { cpu_watch_add(at[i]); cpu_watch_add(at[i] + HLE_PS_CS); }
        }
    } else if (e->hle == 2) {
        if (hlepc_div_pc) cpu_watch_add(hlepc_div_pc);
        if (hlepc_is_hexa(e)) { cpu_watch_add(HLEPC_PICK_H); cpu_watch_add(HLEPC_FLUSH_H); }
        else { cpu_watch_add(HLEPC_PICK_A); cpu_watch_add(HLEPC_FLUSH_A); cpu_watch_add(HLEPC_PICK_B); cpu_watch_add(HLEPC_FLUSH_B); }
    } else if (e->hle == 3) {
        static const uint32_t at[7] = {0x918, 0x990, 0xa98, MIXP_AREA, MIXP_SWAPPED, MIXP_COLOUR, MIXP_TABLES};
        for (int i = 0; i < 7; i++) cpu_watch_add(at[i]);
        cpu_watch_add(mixs.a); cpu_watch_add(mixs.b); cpu_watch_add(mixs.c); cpu_watch_add(mixs.d);
        cpu_watch_add(mixl.head); cpu_watch_add(mixp.find); cpu_watch_add(mixx.head); cpu_watch_add(mixw.head);
        for (int i = 0; i < 3; i++) cpu_watch_add(mixk.head[i]);
    }
}

/* ---- the code window ---------------------------------------------------------------------------------------------------------------------
 * The run of memory around pc that can be fetched from directly: the game's RAM, a 64 KB granule of the ROM (the copy-on-write overlay works
 * in those), the link driver's copy in internal RAM. 0: none (unmapped, or the flash is busy), the long way for this instruction. */
static __attribute__((noinline)) int IRAM_ATTR run_window(Emu *e, uint32_t pc)
{
    const DeviceProfile *d = &e->dev;
    uint32_t lo, hi;                                  /* halfwords may start at lo .. hi - 1 */
    const uint8_t *host;                              /* of lo */
    const int rom = pc - d->rom_base < d->rom_size;
    if (pc - fetch_shadow_lo < fetch_shadow_n) {
        lo = fetch_shadow_lo; hi = lo + fetch_shadow_n; host = fetch_shadow;
    } else if (pc - d->a0ram_base < d->a0ram_size - 1) {
        lo = d->a0ram_base; hi = lo + d->a0ram_size - 1; host = e->a0ram;
    } else if (pc - d->rom_base < d->rom_size - 1) {
        if (!FAST_R_OK(e)) return 0;
        const uint32_t o = (pc - d->rom_base) & ~(ROM_GRAN_SIZE - 1);
        lo = d->rom_base + o; hi = lo + ROM_GRAN_SIZE; host = rom_ptr(e, o);
        if (hi > d->rom_base + d->rom_size - 1) hi = d->rom_base + d->rom_size - 1;
        if (fetch_shadow_n) {                         /* the copy has its own window */
            if (pc < fetch_shadow_lo) { if (hi > fetch_shadow_lo) hi = fetch_shadow_lo; }
            else if (lo < fetch_shadow_lo + fetch_shadow_n) { host += fetch_shadow_lo + fetch_shadow_n - lo; lo = fetch_shadow_lo + fetch_shadow_n; }
        }
    } else if (pc - d->ivram_base < d->ivram_size - 1 && !e->l27.on) {
        lo = d->ivram_base; hi = lo + d->ivram_size - 1; host = e->ivram;
    } else if (pc - d->dstram_base < d->dstram_size - 1) {
        lo = d->dstram_base; hi = lo + d->dstram_size - 1; host = e->dstram;
    } else return 0;
    if (run33.guard_len != 0xFFFFFFFFu && pc - run33.guard_lo < run33.guard_len) {   /* (outside it: only the delay slot of the last jump) */
        const uint32_t glo = run33.guard_lo, ghi = glo + run33.guard_len;
        if (lo < glo) { host += glo - lo; lo = glo; }
        if (hi > ghi) hi = ghi;
    }
    run33.win = host - lo; run33.lo = lo; run33.len = hi - lo;
    run33.fetch = 1u + (tm.on ? (rom ? tm.romf : tm.ramf) : 0u);
    /* The addresses after it: the loop looks again there. Three of them, because an instruction with ext words in front of it can begin inside
     * the window and end behind it. (On the PC the next 64 KB follow; on the board the memory manager's mark is there, "bad class5 encoding
     * baad", and the P's stopped in the middle of a visit, 25 December.) */
    for (uint32_t k = 0, pc_after = (hi + 1) & ~1u; k < 3; k++, pc_after += 2) {
        const uint32_t i = watch_index(pc_after);
        watch_fixed[i / 32] |= 1u << (i & 31); watch_bits[i / 32] |= 1u << (i & 31);
    }
    return 1;
}

/* ---- memory outside the game's RAM and ROM: the accessors as they are ------------------------------------------------------------------- */
static __attribute__((noinline)) uint32_t IRAM_ATTR run_get(Emu *e, uint32_t a, int size)
{
    return size == 1 ? fr8(e, a) : size == 2 ? fr16(e, a) : fr32(e, a);
}
static __attribute__((noinline)) void IRAM_ATTR run_put(Emu *e, uint32_t a, uint32_t v, int size)
{
    if (size == 1) fw8(e, a, (uint8_t)v); else if (size == 2) fw16(e, a, (uint16_t)v); else fw32(e, a, v);
}
/* After something that may have changed more than memory: does the caller have to look before the next instruction? */
static __attribute__((noinline)) int IRAM_ATTR run_ends(Emu *e)
{
    return e->stopped || e->halted || (e->pending_irq && e->f_ie && e->pending_level > e->il) || (hle_stall && e->il <= hle_stall_il) ||
           (e->link && (e->irg_tx_burst || e->irg_rx_have)) || e->sp > run33.guard_sp;
}

/* The ROM's memory has moved (a granule was copied for writing): the window is looked up again. */
void cpu_window_reset(void) { run33.len = 0; }

/* Can cpu_run start here? Everything cpu_step looks at first that is not an address. */
int IRAM_ATTR cpu_can_run(const Emu *e)
{
    return !(e->stopped || e->halted || (e->pending_irq && e->f_ie && e->pending_level > e->il) || (hle_stall && e->il <= hle_stall_il) ||
             e->n_pc_hook || e->post_ir_trace || (e->link && (e->irg_tx_burst || e->irg_rx_have)));
}

#ifndef ESP_PLATFORM
#define RUN_RING(at)       (e->trace_ring[e->trace_ring_pos++ & TRACE_RING_M] = (at))
#define RUN_RING_EXT()     (e->trace_ring_pos--)
#define RUN_RING_JUMP(at)
#define RUN_TRACE(f, ...)  do { if (e->call_nranges) f(e, __VA_ARGS__); } while (0)
#define RUN_NO_TRACE(e)    (!(e)->call_nranges)
#else
#define RUN_RING(at)
#define RUN_RING_EXT()
#define RUN_RING_JUMP(at)  (e->trace_ring[e->trace_ring_pos++ & TRACE_RING_M] = (at))   /* on the board the ring holds the jumps */
#define RUN_TRACE(f, ...)
#define RUN_NO_TRACE(e)    1
#endif

#include "blocks.h"

/* Runs instructions from pc on until the low 32 bits of the cycle count reach `end` (a peripheral tick is due) or one of the things above
 * asks for the caller; at least one instruction. Returns how many ran (with the timing model on: about how many). */
uint32_t IRAM_ATTR cpu_run(Emu *e, uint32_t end)
{
    /* What to do is found by the instruction's first byte; an instruction with ext words in front of it has its own entries, which take the
     * immediate from x. gen: exec_insn, as before. */
#define R4(l) l, l, l, l
    static const void *const RUN_TABLE op[256] = {
        /* 00 */ &&c0_0, &&gen, &&c0_1, &&gen, &&gen, &&gen, &&c0_3, &&c0_3d,
        /* 08 */ &&jgt, &&jgtd, &&jge, &&jged, &&jlt, &&jltd, &&jle, &&jled, &&jugt, &&jugtd, &&juge, &&juged, &&jult, &&jultd, &&jule, &&juled,
        /* 18 */ &&jeq, &&jeqd, &&jne, &&jned, &&call, &&calld, &&jp, &&jpd,
        /* 20 */ &&ldb, &&ldbp, &&add_rr, &&srl_16, &&ldub, &&ldubp, &&sub_rr, &&sll_16, &&ldh, &&ldhp, &&cmp_rr, &&sra_16, &&lduh, &&lduhp, &&ld_rr, &&sll_16,
        /* 30 */ &&ldw, &&ldwp, &&and_rr, &&gen, &&stb, &&stbp, &&or_rr, &&gen, &&sth, &&sthp, &&xor_rr, &&gen, &&stw, &&stwp, &&not_rr, &&gen,
        /* 40 */ R4(&&ldb_s), R4(&&ldub_s), R4(&&ldh_s), R4(&&lduh_s), R4(&&ldw_s), R4(&&stb_s), R4(&&sth_s), R4(&&stw_s),
        /* 60 */ R4(&&add_i), R4(&&sub_i), R4(&&cmp_i), R4(&&ld_i), R4(&&and_i), R4(&&or_i), R4(&&xor_i), R4(&&not_i),
        /* 80 */ R4(&&addsp), R4(&&subsp), &&srl_i, &&srl_r, &&srl_r, &&srl_r, &&sll_i, &&sll_r, &&sll_r, &&sll_r, &&sra_i, &&sra_r, &&gen, &&sra_r,
        /* 94 */ &&sll_i, &&sll_r, &&sll_r, &&sll_r, &&rr_i, &&gen, &&gen, &&gen, &&rl_i, &&gen, &&gen, &&gen,
        /* a0 */ &&gen, &&sxb, &&mlth, &&gen, &&ld_ss, &&zxb, &&mltuh, &&gen, &&btst, &&sxh, &&mltw, &&gen, &&bclr, &&zxh, &&mltuw, &&gen,
        /* b0 */ &&bset, &&gen, &&gen, &&gen, &&bnot, &&gen, &&gen, &&gen, R4(&&gen), R4(&&gen),
        /* c0 */ R4(&&ext), R4(&&ext), R4(&&ext), R4(&&ext), R4(&&ext), R4(&&ext), R4(&&ext), R4(&&ext),
        /* e0 */ R4(&&gen), R4(&&gen), R4(&&gen), R4(&&gen), R4(&&gen), R4(&&gen), R4(&&gen), R4(&&gen)};
    static const void *const RUN_TABLE opx[256] = {
        /* 00 */ R4(&&genx), R4(&&genx),
        /* 08 */ &&jgt_x, &&jgtd_x, &&jge_x, &&jged_x, &&jlt_x, &&jltd_x, &&jle_x, &&jled_x, &&jugt_x, &&jugtd_x, &&juge_x, &&juged_x, &&jult_x, &&jultd_x, &&jule_x, &&juled_x,
        /* 18 */ &&jeq_x, &&jeqd_x, &&jne_x, &&jned_x, &&call_x, &&calld_x, &&jp_x, &&jpd_x,
        /* 20 */ &&ldb_x, &&genx, &&add_x, &&genx, &&ldub_x, &&genx, &&sub_x, &&genx, &&ldh_x, &&genx, &&cmp_x, &&genx, &&lduh_x, &&genx, &&genx, &&genx,
        /* 30 */ &&ldw_x, &&genx, &&and_x, &&genx, &&stb_x, &&genx, &&or_x, &&genx, &&sth_x, &&genx, &&xor_x, &&genx, &&stw_x, &&genx, &&genx, &&genx,
        /* 40 */ R4(&&ldb_sx), R4(&&ldub_sx), R4(&&ldh_sx), R4(&&lduh_sx), R4(&&ldw_sx), R4(&&stb_sx), R4(&&sth_sx), R4(&&stw_sx),
        /* 60 */ R4(&&add_ix), R4(&&sub_ix), R4(&&cmp_ix), R4(&&ld_ix), R4(&&and_ix), R4(&&or_ix), R4(&&xor_ix), R4(&&not_ix),
        /* 80 */ R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx),
        /* a0 */ &&genx, &&genx, &&genx, &&genx, &&genx, &&genx, &&genx, &&genx, &&btst_x, &&genx, &&genx, &&genx, &&bclr_x, &&genx, &&genx, &&genx,
        /* b0 */ &&bset_x, &&genx, &&genx, &&genx, &&bnot_x, &&genx, &&genx, &&genx, R4(&&genx), R4(&&genx),
        /* c0 */ R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx),
        /* e0 */ R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx), R4(&&genx)};
    enum { SLOT_NONE, SLOT_STAY, SLOT_JUMP, SLOT_CALL, SLOT_RET };

    uint32_t *const r = e->r;
    uint8_t *const ram = e->a0ram;
    uint32_t pc = e->pc, cyc = (uint32_t)e->cycles;
    const uint32_t cyc0 = cyc;
    uint32_t hw, x = 0, a, b, v, inc;
    uint32_t slot = SLOT_NONE, slot_pc = 0, end2 = 0, words = 0;
    uint32_t e0 = 0, e1 = 0, en = 0;                  /* the ext words of the instruction being run, for exec_insn */
    /* the flags: N is bit 31 of fn, Z is fz == 0, V is bit 31 of fv, C is ca < cb */
    uint32_t fn, fz, fv, ca, cb;
    const uint8_t *win = run33.win;
    uint32_t wlo = run33.lo, wlen = run33.len, fetch = run33.fetch;
    const uint32_t tmm = tm.on ? 0xFFFFFFFFu : 0, tram = tm.on ? tm.ram : 0, trom16 = tm.on ? tm.rom : 0, trom32 = tm.on ? 2u * (1u + tm.rom) - 1u : 0;
    const uint32_t rbase = e->dev.rom_base, irflag = e->dev.ir_mode_flag ? e->dev.ir_mode_flag : 0xFFFFFFFFu;
    uint32_t rlim, slo, sspan;                        /* a store is just a store from slo on, for sspan bytes: decoded code lies below */
    uint32_t in_blocks = 0, blk_cyc = 0;              /* instructions run in blocks (blocks.h), and the cycles of those */
    const int blocks = blk_pool && run33.guard_len == 0xFFFFFFFFu && run33.guard_sp == 0xFFFFFFFFu && end - cyc < 0x8000u && RUN_NO_TRACE(e);
    e->hle_stalled = 0;
    tm_insn = tm.on;
    if (blocks && cyc - blk_seen_since > BLK_FORGET) { blk_seen_since = cyc; memset(blk_seen, 0, sizeof blk_seen); }

#define LIMITS() do { rlim = FAST_R_OK(e) ? e->dev.rom_size - 3 : 0; slo = blk_ram_hi; sspan = RUN_WRITES_PLAIN(e) && slo < RUN_RAM ? RUN_RAM - slo : 0; } while (0)
#define LOAD_FLAGS() do { fn = e->f_n ? 0x80000000u : 0; fz = !e->f_z; fv = e->f_v ? 0x80000000u : 0; ca = 0; cb = e->f_c; } while (0)
#define STORE_FLAGS() do { e->f_n = (uint8_t)(fn >> 31); e->f_z = fz == 0; e->f_v = (uint8_t)(fv >> 31); e->f_c = ca < cb; } while (0)
#define OUT_CYC() do { e->pc = pc; e->cycles += (uint32_t)(cyc - (uint32_t)e->cycles); } while (0)
#define IN_CYC() (cyc = (uint32_t)e->cycles)
#define RD r[hw & 15u]
#define RS r[(hw >> 4) & 15u]
#define T(n) (cyc += (uint32_t)(n) & tmm)
#define IMM6U ((hw >> 4) & 63u)
#define IMM6S ((uint32_t)((int32_t)(hw << 22) >> 26))
    LIMITS();
    LOAD_FLAGS();
    if (!rlim) wlen = 0;                              /* the flash is busy: no window into it */
    goto window;                                      /* (looks whether the window still fits) */

next:                                                 /* pc moved on by itself */
    if ((int32_t)(cyc - end) >= 0) goto due;
    { const uint32_t w = pc >> 1; if (watch_bits[(w >> 5) & (WATCH_BITS / 32 - 1)] >> (w & 31) & 1) goto watched; }
fetch:
    hw = *(const mem16 *)(win + pc);
    RUN_RING(pc);
    pc += 2; cyc += fetch;
    goto *op[hw >> 8];

jumped:                                               /* pc is another address */
    if ((int32_t)(cyc - end) >= 0) goto due;
    { const uint32_t w = pc >> 1; if ((watch_bits[(w >> 5) & (WATCH_BITS / 32 - 1)] >> (w & 31) & 1) && watch_listed(pc)) goto out; }
    if (blocks && rlim) {                             /* decoded code from here on? (slot is SLOT_NONE) */
        Blk *k = blk_find(pc);
        if (k == &blk_none) {
            uint16_t *const seen = &blk_seen[BLK_HASH(pc)];
            if ((*seen ^ pc << 2) & 0xFFF8u) *seen = (uint16_t)(pc << 2 & 0xFFF8u);
            else if ((*seen & 7u) < BLK_VISITS) ++*seen;
            else {
                if (pc - wlo >= wlen) {
                    if (pc >> 28 || !run_window(e, pc)) goto window;
                    win = run33.win; wlo = run33.lo; wlen = run33.len; fetch = run33.fetch;
                }
                k = blk_make(e, win, pc, wlo + wlen, fetch);
                LIMITS();
            }
        }
        if ((int32_t)(cyc + k->worst - end) <= 0 && watch_cand - k->pc >= k->bytes) {
            blk_io.cyc = cyc; blk_io.end = end; blk_io.fn = fn; blk_io.fz = fz; blk_io.fv = fv; blk_io.ca = ca; blk_io.cb = cb;
            const int why = blk_run(e, k);
            blk_cyc += blk_io.cyc - cyc; in_blocks += blk_io.count; blk_counts[2] += blk_io.count; blk_counts[3]++;
            pc = blk_io.pc; cyc = blk_io.cyc; fn = blk_io.fn; fz = blk_io.fz; fv = blk_io.fv; ca = blk_io.ca; cb = blk_io.cb;
            RUN_RING_JUMP(pc);
            if (why == 1) goto after_other;
            if (why == 0) goto jumped;                /* (2: the instruction here is not for a block) */
        }
    }
    if (pc - wlo < wlen) goto fetch;
    goto window;

watched:
    if (watch_listed(pc)) goto out;
window:
    if (pc - wlo < wlen) goto fetch;
    a = pc & 0x0FFFFFFFu;                             /* 28-bit address bus */
    if (a - run33.guard_lo >= run33.guard_len && slot == SLOT_NONE && cyc != cyc0) goto out;
    pc = a;
    if (run_window(e, pc)) {
        win = run33.win; wlo = run33.lo; wlen = run33.len; fetch = run33.fetch;
        goto fetch;
    }
    wlo = 1; wlen = run33.len = 0;                    /* the long way, and only for this one */
    if (!pc_mapped(e, pc)) { STORE_FLAGS(); OUT_CYC(); bad_pc(e); goto gone; }
    if (slot == SLOT_NONE) end = cyc; else end2 = cyc;
    OUT_CYC(); hw = fetch16(e, pc); IN_CYC();
    fetch = 1u + (tm.on ? (pc - e->dev.rom_base < e->dev.rom_size ? tm.romf : tm.ramf) : 0u);
    RUN_RING(pc);
    pc += 2; cyc += fetch;
    goto *op[hw >> 8];

due:
    if (slot == SLOT_NONE) goto out;
    end = end2;                                       /* the instruction in a jump's delay slot has run: now the jump */
    switch (slot) {
    case SLOT_JUMP: pc = slot_pc; break;
    case SLOT_CALL: slot = SLOT_NONE; v = pc; pc = slot_pc; goto push_pc;
    case SLOT_RET:  slot = SLOT_NONE; goto pop_pc;
    default: break;
    }
    slot = SLOT_NONE;
    goto jumped;

    /* ---- ext words ---- */
ext:
    RUN_RING_EXT();
    e0 = hw & 0x1FFFu; words++;
    if (pc - wlo < wlen) hw = *(const mem16 *)(win + pc); else { OUT_CYC(); hw = fetch16(e, pc); IN_CYC(); }
    if ((hw >> 13) != 6) {
        en = 1;
        if (hw >= 0x6000u) {                          /* add, sub: unsigned; the others: signed */
            x = e0 << 6 | IMM6U;
            if (hw >= 0x6800u) x = (x ^ 0x40000u) - 0x40000u;
        } else if (hw >= 0x4000u) x = e0 << 6 | IMM6U;
        else if (hw >= 0x2000u) x = e0;
        else x = ((e0 ^ 0x1000u) - 0x1000u) << 9 | (hw & 0xFFu) << 1;
        if (hw >= 0xA000u) x = e0;
    } else {
        e1 = hw & 0x1FFFu; en = 2; words++;
        pc += 2; cyc += fetch;
        if (pc - wlo < wlen) hw = *(const mem16 *)(win + pc); else { OUT_CYC(); hw = fetch16(e, pc); IN_CYC(); }
        if ((hw >> 13) == 6) { pc += 2; cyc += fetch; STORE_FLAGS(); OUT_CYC(); e->ext_count = 3; stop(e, pc, "more than two ext prefixes", hw); goto gone; }
        if (hw >= 0xA000u) x = e0 << 13 | e1;
        else if (hw >= 0x4000u) x = e0 << 19 | e1 << 6 | IMM6U;
        else if (hw >= 0x2000u) x = e0 << 13 | e1;
        else x = (e0 & 0x1FF8u) << 19 | e1 << 9 | (hw & 0xFFu) << 1;
    }
    RUN_RING(pc);
    pc += 2; cyc += fetch;
    goto *opx[hw >> 8];

    /* ---- everything else: exec_insn ---- */
gen:
    en = 0;
genx:
    STORE_FLAGS(); OUT_CYC();
    e->ext_count = (int)en; e->ext_val[0] = e0; e->ext_val[1] = e1;
    exec_insn(e, (uint16_t)hw, pc - 2, slot != SLOT_NONE);
    pc = e->pc; IN_CYC(); LOAD_FLAGS();
after_other:                                          /* the map, the limits, an interrupt, a halt: anything may be new */
    LIMITS();
    wlen = rlim ? run33.len : 0; wlo = run33.lo; win = run33.win; fetch = run33.fetch;
    if (run_ends(e)) { if (slot == SLOT_NONE) end = cyc; else end2 = cyc; }
    goto jumped;

    /* ---- jumps ---- */
#define JUMP_X ((uint32_t)(int32_t)(int8_t)hw * 2u)
#define COND(name, test) \
    name: x = JUMP_X; name##_x: if (test) goto taken; goto not_taken; \
    name##d: x = JUMP_X; name##d_x: if (test) goto taken_d; goto not_taken_d;
    COND(jgt, fz != 0 && (int32_t)(fn ^ fv) >= 0)
    COND(jge, (int32_t)(fn ^ fv) >= 0)
    COND(jlt, (int32_t)(fn ^ fv) < 0)
    COND(jle, fz == 0 || (int32_t)(fn ^ fv) < 0)
    COND(jugt, fz != 0 && ca >= cb)
    COND(juge, ca >= cb)
    COND(jult, ca < cb)
    COND(jule, fz == 0 || ca < cb)
    COND(jeq, fz == 0)
    COND(jne, fz != 0)
jp: x = JUMP_X;
jp_x:
taken:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(2); RUN_RING_JUMP(pc - 2);
    pc = pc - 2 + x;
    goto jumped;
not_taken:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(1);
    goto next;
jpd: x = JUMP_X;
jpd_x:
taken_d:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(1); RUN_RING_JUMP(pc - 2);
    slot_pc = pc - 2 + x; slot = SLOT_JUMP;
    goto to_slot;
not_taken_d:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(1);
    slot = SLOT_STAY;
to_slot:                                              /* the next instruction runs with nothing in between, then `due` goes on */
    end2 = end; end = cyc;
    if (pc - wlo < wlen) goto fetch;
    goto window;
jump_in_slot:
    fprintf(stderr, "[cpu] warning: branch in delay slot at %08x\n", pc - 2);
    goto next;

calld: x = JUMP_X;
calld_x:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(2);
    slot_pc = pc - 2 + x; slot = SLOT_CALL;
    goto to_slot;
call: x = JUMP_X;
call_x:
    if (slot != SLOT_NONE) goto jump_in_slot;
    T(3);
    v = pc; pc = pc - 2 + x;
push_pc:                                              /* v: the return address, pc: where to */
    RUN_RING_JUMP(v - 2);
    a = e->sp - 4; e->sp = a;
    if (a - slo < sspan) { *(mem32 *)(ram + a) = v; cyc += tram; }
    else { OUT_CYC(); run_put(e, a, v, 4); IN_CYC(); }
    RUN_TRACE(trace_call, pc, v - 2);
    goto jumped;
pop_pc:
    a = e->sp;
    if (a < RUN_RAM) { pc = *(mem32 *)(ram + a); cyc += tram; }
    else { OUT_CYC(); pc = run_get(e, a, 4); IN_CYC(); }
    e->sp = a + 4;
    RUN_TRACE(trace_ret, pc);
    if (a + 4 > run33.guard_sp) end = cyc;
    goto jumped;

c0_3:                                                 /* call rb, ret, jp rb */
    switch (hw & 0xF0u) {
    case 0x00: T(3); v = pc; pc = RD; goto push_pc;
    case 0x40: T(3); RUN_RING_JUMP(pc - 2); goto pop_pc;
    case 0x80: T(2); RUN_RING_JUMP(pc - 2); { const uint32_t from = pc - 2; pc = RD; RUN_TRACE(trace_jump, pc, from); (void)from; } goto jumped;
    default: goto gen;
    }
c0_3d:                                                /* call.d rb, ret.d, jp.d rb */
    if (slot != SLOT_NONE) goto gen;
    switch (hw & 0xF0u) {
    case 0x00: T(2); slot_pc = RD; slot = SLOT_CALL; goto to_slot;
    case 0x40: T(2); slot = SLOT_RET; goto to_slot;
    case 0x80: T(1); slot_pc = RD; slot = SLOT_JUMP; RUN_TRACE(trace_jump, slot_pc, pc - 2); goto to_slot;
    default: goto gen;
    }
c0_0:                                                 /* nop, push, pop (slp, halt, pushs, pops, ld.cf: exec_insn) */
    if (hw < 0x10u) goto next;
    if ((hw & 0xF0u) == 0x10u) {
        T(1); a = e->sp - 4; e->sp = a; v = RD; inc = 0;
        goto put32;
    }
    if ((hw & 0xF0u) == 0x50u) {
        T(1); a = e->sp;
        if (a < RUN_RAM) { v = *(mem32 *)(ram + a); cyc += tram; }
        else { OUT_CYC(); v = run_get(e, a, 4); IN_CYC(); }
        e->sp = a + 4; RD = v;
        if (a + 4 > run33.guard_sp) goto sp_up;
        goto next;
    }
    goto gen;
c0_1:                                                 /* pushn, popn */
    b = (hw & 15u) + 1;
    a = e->sp;
    if ((hw & 0xF0u) == 0x00u && a - 4 * b - slo < sspan && a <= RUN_RAM + 3) {
        T(b);
        do { a -= 4; b--; *(mem32 *)(ram + a) = r[b]; cyc += tram; } while (b);
        e->sp = a;
        goto next;
    }
    if ((hw & 0xF0u) == 0x40u && a < RUN_RAM && a + 4 * b <= RUN_RAM + 3) {
        T(b);
        for (v = 0; v < b; v++, a += 4) { r[v] = *(mem32 *)(ram + a); cyc += tram; }
        e->sp = a;
        if (a > run33.guard_sp) goto sp_up;
        goto next;
    }
    goto gen;
addsp:
    e->sp += (hw & 0x3FFu) * 4;
    if (e->sp > run33.guard_sp) goto sp_up;
    goto next;
subsp:
    e->sp -= (hw & 0x3FFu) * 4;
    goto next;
sp_up:
    if (slot == SLOT_NONE) end = cyc; else end2 = cyc;
    goto next;

    /* ---- loads: a = the address, inc = what [rb]+ adds ---- */
ldb_x:  a = RS + x; T(1); inc = 0; goto get8s;
ldbp:   a = RS; T(1); inc = 1; goto get8s;
ldb_sx: a = e->sp + x; T(1); inc = 0; goto get8s;
ldb_s:  a = e->sp + IMM6U; T(1); inc = 0; goto get8s;
ldb:    a = RS; inc = 0;
get8s:
    if (a < RUN_RAM) { v = (uint32_t)(int32_t)(int8_t)ram[a]; cyc += tram; }
    else { OUT_CYC(); v = (uint32_t)(int32_t)(int8_t)run_get(e, a, 1); IN_CYC(); }
    goto got;
ldub_x:  a = RS + x; T(1); inc = 0; goto get8;
ldubp:   a = RS; T(1); inc = 1; goto get8;
ldub_sx: a = e->sp + x; T(1); inc = 0; goto get8;
ldub_s:  a = e->sp + IMM6U; T(1); inc = 0; goto get8;
ldub:    a = RS; inc = 0;
get8:
    if (a < RUN_RAM) { v = ram[a]; cyc += tram; }
    else if (a - rbase < rlim) { v = *rom_ptr(e, a - rbase); cyc += trom16; }
    else { OUT_CYC(); v = run_get(e, a, 1); IN_CYC(); }
got:
    RD = v;
    if (inc) RS += inc;
    goto next;
ldh_x:  a = RS + x; T(1); inc = 0; goto get16s;
ldhp:   a = RS; T(1); inc = 2; goto get16s;
ldh_sx: a = e->sp + x; T(1); inc = 0; goto get16s;
ldh_s:  a = e->sp + IMM6U * 2; T(1); inc = 0; goto get16s;
ldh:    a = RS; inc = 0;
get16s:
    if (a < RUN_RAM) { v = (uint32_t)(int32_t)(int16_t)*(mem16 *)(ram + a); cyc += tram; }
    else { OUT_CYC(); v = (uint32_t)(int32_t)(int16_t)run_get(e, a, 2); IN_CYC(); }
    goto got;
lduh_x:  a = RS + x; T(1); inc = 0; goto get16;
lduhp:   a = RS; T(1); inc = 2; goto get16;
lduh_sx: a = e->sp + x; T(1); inc = 0; goto get16;
lduh_s:  a = e->sp + IMM6U * 2; T(1); inc = 0; goto get16;
lduh:    a = RS; inc = 0;
get16:
    if (a < RUN_RAM) { v = *(mem16 *)(ram + a); cyc += tram; }
    else if (a - rbase < rlim) {
        v = *(const mem16 *)rom_ptr(e, a - rbase);
        if (trom16 && a - fetch_shadow_lo >= fetch_shadow_n) cyc += trom16;   /* (a halfword of the copied link driver costs nothing extra: cpu.h fr16) */
    } else { OUT_CYC(); v = run_get(e, a, 2); IN_CYC(); }
    goto got;
ldw_x:  a = RS + x; T(1); inc = 0; goto get32;
ldwp:   a = RS; T(1); inc = 4; goto get32;
ldw_sx: a = e->sp + x; T(1); inc = 0; goto get32;
ldw_s:  a = e->sp + IMM6U * 4; T(1); inc = 0; goto get32;
ldw:    a = RS; inc = 0;
get32:
    if (a < RUN_RAM) { v = *(mem32 *)(ram + a); cyc += tram; }
    else if (a - rbase < rlim && (a & 3u) == 0) { v = *(const mem32 *)rom_ptr(e, a - rbase); cyc += trom32; }
    else { OUT_CYC(); v = run_get(e, a, 4); IN_CYC(); }
    goto got;

    /* ---- stores ---- */
stb_x:  a = RS + x; T(1); inc = 0; goto put8;
stbp:   a = RS; T(1); inc = 1; goto put8;
stb_sx: a = e->sp + x; T(1); inc = 0; goto put8;
stb_s:  a = e->sp + IMM6U; T(1); inc = 0; goto put8;
stb:    a = RS; inc = 0;
put8:
    v = RD;
    if (a - slo < sspan && a != irflag) { ram[a] = (uint8_t)v; cyc += tram; goto stored; }
    b = 1;
    goto put_other;
sth_x:  a = RS + x; T(1); inc = 0; goto put16;
sthp:   a = RS; T(1); inc = 2; goto put16;
sth_sx: a = e->sp + x; T(1); inc = 0; goto put16;
sth_s:  a = e->sp + IMM6U * 2; T(1); inc = 0; goto put16;
sth:    a = RS; inc = 0;
put16:
    v = RD;
    if (a - slo < sspan) { *(mem16 *)(ram + a) = (uint16_t)v; cyc += tram; goto stored; }
    b = 2;
    goto put_other;
stw_x:  a = RS + x; T(1); inc = 0; goto put32v;
stwp:   a = RS; T(1); inc = 4; goto put32v;
stw_sx: a = e->sp + x; T(1); inc = 0; goto put32v;
stw_s:  a = e->sp + IMM6U * 4; T(1); inc = 0; goto put32v;
stw:    a = RS; inc = 0;
put32v:
    v = RD;
put32:
    if (a - slo < sspan) { *(mem32 *)(ram + a) = v; cyc += tram; goto stored; }
    b = 4;
put_other:                                            /* the panel, a register, the flash; or the RAM while its writes are being noted */
    OUT_CYC(); run_put(e, a, v, (int)b); IN_CYC();
    if (inc) RS += inc;
    if (a < 0x10000u || a - e->dev.ivram_base < 0x8000u || a == e->dev.lcd_data_addr) goto next;   /* memory or a pixel: nothing else can be new */
    if (a - rbase < e->dev.rom_size) run33.len = 0;   /* a flash command: the bytes there, or how they read, may be new */
    goto after_other;
stored:
    if (inc) RS += inc;
    goto next;

    /* ---- arithmetic ---- */
#define NZ(val) (fn = fz = (val))
add_i:  x = IMM6U;
add_ix: a = RD; b = x; goto do_add;
add_x:  a = RS; b = x; goto do_add;
add_rr: a = RD; b = RS;
do_add:
    v = a + b; RD = v; NZ(v);
    fv = ~(a ^ b) & (a ^ v); ca = v; cb = a;
    goto next;
sub_i:  x = IMM6U;
sub_ix: a = RD; b = x; goto do_sub;
sub_x:  a = RS; b = x; goto do_sub;
sub_rr: a = RD; b = RS;
do_sub:
    v = a - b; RD = v; NZ(v);
    fv = (a ^ b) & (a ^ v); ca = a; cb = b;
    goto next;
cmp_i:  x = IMM6S;
cmp_ix: a = RD; b = x; goto do_cmp;
cmp_x:  a = RS; b = x; goto do_cmp;
cmp_rr: a = RD; b = RS;
do_cmp:
    v = a - b; NZ(v);
    fv = (a ^ b) & (a ^ v); ca = a; cb = b;
    goto next;
ld_i:   x = IMM6S;
ld_ix:  RD = x;
    goto next;
ld_rr:  RD = RS;
    goto next;
and_i:  x = IMM6S;
and_ix: v = RD & x; goto logic;
and_x:  v = RS & x; goto logic;
and_rr: v = RD & RS; goto logic;
or_i:   x = IMM6S;
or_ix:  v = RD | x; goto logic;
or_x:   v = RS | x; goto logic;
or_rr:  v = RD | RS; goto logic;
xor_i:  x = IMM6S;
xor_ix: v = RD ^ x; goto logic;
xor_x:  v = RS ^ x; goto logic;
xor_rr: v = RD ^ RS; goto logic;
not_i:  x = IMM6S;
not_ix: v = ~x; goto logic;
not_rr: v = ~RS;
logic:
    RD = v; NZ(v); fv = 0;
    goto next;

srl_16: v = RD >> (((hw >> 4) & 15u) + 16u); goto shifted;
srl_i:  v = RD >> ((hw >> 4) & 15u); goto shifted;
srl_r:  v = RD >> (RS & 31u); goto shifted;
sll_16: v = RD << (((hw >> 4) & 15u) + 16u); goto shifted;
sll_i:  v = RD << ((hw >> 4) & 15u); goto shifted;
sll_r:  v = RD << (RS & 31u); goto shifted;
sra_16: v = (uint32_t)((int32_t)RD >> (((hw >> 4) & 15u) + 16u)); goto shifted;
sra_i:  v = (uint32_t)((int32_t)RD >> ((hw >> 4) & 15u)); goto shifted;
sra_r:  v = (uint32_t)((int32_t)RD >> (RS & 31u)); goto shifted;
rr_i:   b = (hw >> 4) & 15u; v = RD; if (b) v = v >> b | v << (32u - b); goto shifted;
rl_i:   b = (hw >> 4) & 15u; v = RD; if (b) v = v << b | v >> (32u - b);
shifted:
    RD = v; NZ(v);
    goto next;

    /* ---- class 5 ---- */
sxb: RD = (uint32_t)(int32_t)(int8_t)RS; goto next;
zxb: RD = RS & 0xFFu; goto next;
sxh: RD = (uint32_t)(int32_t)(int16_t)RS; goto next;
zxh: RD = RS & 0xFFFFu; goto next;
ld_ss:                                                /* ld.w rd,%alr / %ahr */
    v = (hw >> 4) & 15u;
    if (v == 2) { T(1); RD = e->alr; goto next; }
    if (v == 3) { T(2); RD = e->ahr; goto next; }
    goto gen;
mlth:  T(4); e->alr = (uint32_t)((int32_t)(int16_t)RD * (int32_t)(int16_t)RS); goto next;
mltuh: T(4); e->alr = (RD & 0xFFFFu) * (RS & 0xFFFFu); goto next;
mltw:  { T(6); const int64_t p = (int64_t)(int32_t)RD * (int32_t)RS; e->alr = (uint32_t)p; e->ahr = (uint32_t)((uint64_t)p >> 32); goto next; }
mltuw: { T(6); const uint64_t p = (uint64_t)RD * RS; e->alr = (uint32_t)p; e->ahr = (uint32_t)(p >> 32); goto next; }
btst:   x = 0; inc = 1; goto btst_1;
btst_x: inc = 2;
btst_1:
    a = RS + x; T(inc);
    if (a < RUN_RAM) { v = ram[a]; cyc += tram; }
    else { OUT_CYC(); v = run_get(e, a, 1); IN_CYC(); }
    fz = v & 1u << (hw & 7u);
    goto next;
    /* bclr, bset, bnot: read, change, write back */
#define BIT_OP(name, change) \
    name: x = 0; T(2); goto name##_1; \
    name##_x: T(3); \
    name##_1: a = RS + x; b = 1u << (hw & 7u); \
        if (a < RUN_RAM) { v = ram[a]; cyc += tram; } else { OUT_CYC(); v = run_get(e, a, 1); IN_CYC(); } \
        v = (change); goto bit_put;
    BIT_OP(bclr, v & ~b)
    BIT_OP(bset, v | b)
    BIT_OP(bnot, v ^ b)
bit_put:
    inc = 0;
    if (a - slo < sspan && a != irflag) { ram[a] = (uint8_t)v; cyc += tram; goto next; }
    b = 1;
    goto put_other;

out:
    STORE_FLAGS();
    OUT_CYC();
gone:
    tm_insn = 0;
    cyc -= cyc0 + blk_cyc;
    return in_blocks + (tm.on ? cyc / (tm.romf + 2u) : cyc - words);
}

#endif
