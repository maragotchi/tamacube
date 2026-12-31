/* The S1C33 interpreter's decoded blocks.
 *
 * cpu_run (run.h) takes every instruction apart each time it runs: about 80 cycles of the board's CPU for one of the game's (measured on
 * CATCH ME, a download game of the P's, 24 December), most of them for things that are the same every time: the fetch, the operands, the ext
 * words, whether the address is on the watch list, whether the tick is due. So code that comes round again and again is kept decoded: a block is
 * the instructions from one address up to a jump, each as the address of what does it, its registers and its complete operand. blk_run goes from
 * block to block for as long as the next one fits before the tick; all the rest (the last instructions of a tick, watched addresses, the rare
 * instructions, code seen once) stays with cpu_run. What an instruction does is the same in both, cycle for cycle: 18 games were run on the PC
 * with and without, everything in them compared after every tick.
 *
 * A block that jumps back to its own start and changes nothing on the way, or nothing but one counter, is a loop that waits: for a byte in the
 * RAM that an interrupt sets, or for a time. How many rounds of it fit before the tick, and before the counter ends it, is worked out, and they
 * all pass at once (blk_loop, `again` in blk_run): 91 % of the 4U's TOUCH! screen, and the P's infrared carrier.
 *
 * What makes blocks go away, all of them at once: a write into the RAM they were made from (wlog_write), any write to the flash (rom_wptr), a
 * new watch list, a reset or a loaded game, a change of the timing model, and the memory for them being full.
 */
#ifndef BLOCKS33_H
#define BLOCKS33_H

typedef struct {
    const void *op;                                   /* what does it: a label in blk_run */
    uintptr_t x;                                      /* the immediate operand, or where a jump goes: an address, later the block there */
    uint8_t d, s;                                     /* its registers */
    uint8_t at;                                       /* the address after it, in halfwords from the block's start */
    uint8_t rem;                                      /* the block's cycles that come after it */
} BlkOp;

typedef struct {
    uint32_t pc;
    uint16_t worst;                                   /* the most cycles it can take (with the timing model on that depends on the addresses) */
    uint8_t cost, bytes;                              /* the cycles that do not; its length */
    uint8_t count, loop;                              /* instructions; a waiting loop: LOOP_.., and after its operations what blk_loop found out */
    BlkOp op[];
} Blk;
enum { LOOP_NONE, LOOP_STILL, LOOP_COUNTS };          /* nothing changes from one round to the next; one register does, by the same step */

#define BLK_SLOTS   512u                              /* blocks are found by their address in here */
#define BLK_MAX_OPS 40
#define BLK_NEVER   0xFFFFu                           /* (worst) no block can be made here */
static Blk blk_none = {1, BLK_NEVER, 0, 0, 0, 0};
static Blk *blk_slot[BLK_SLOTS];
#define BLK_VISITS  4u                                /* code is decoded when it comes round for the 5th time ... */
#define BLK_FORGET  4000000u                          /* ... within so many cycles, 0.2 s: what runs now and then is not worth it */
static uint16_t blk_seen[BLK_SLOTS];                  /* where the visits are counted: 13 bits of the address, the count */
static uint32_t blk_seen_since;
static uintptr_t blk_own[512 * sizeof(BlkOp) / sizeof(uintptr_t)];    /* 6 KB on the board, inside the chip: with 16 KB hardly more would fit a scene's code, below 4 KB it does not */
static uint8_t *blk_pool = (uint8_t *)blk_own;
static uint32_t blk_size = sizeof blk_own, blk_used = 1, blk_gone;    /* blk_gone: they went away while one of them ran */
uint32_t blk_ram_lo = 0, blk_ram_hi = 0;              /* the RAM that blocks were made from */
uint32_t blk_counts[5];                               /* for the reports: made, times all were thrown away, instructions run in them, times they were entered, instructions of waiting loops passed at once */

static struct { uint32_t pc, cyc, end, fn, fz, fv, ca, cb, count; } blk_io;   /* between cpu_run and blk_run */
static struct { Blk *b; uint32_t cyc, count, outside; } blk_round;            /* a waiting loop's last round */
static uint32_t blk_outside;                          /* how often a block has read from outside the RAM and the ROM */

#define BLK_HASH(pc) (((pc) >> 1 ^ (pc) >> 10) & (BLK_SLOTS - 1))

/* All of them away. */
void cpu_blocks_drop(void)
{
    blk_gone = 1; blk_ram_lo = blk_ram_hi = 0;
    if (!blk_used) return;
    blk_used = 0; blk_counts[1]++;
    for (uint32_t i = 0; i < BLK_SLOTS; i++) blk_slot[i] = &blk_none;
}

/* Other memory for them, or none and no blocks: for the comparisons on the PC. */
void cpu_blocks_memory(void *mem, uint32_t size)
{
    blk_pool = (uint8_t *)mem; blk_size = mem ? size : 0; blk_used = 1;
    cpu_blocks_drop();
    memset(blk_seen, 0, sizeof blk_seen);
}

static inline __attribute__((always_inline)) Blk *blk_find(uint32_t pc)
{
    const uint32_t i = BLK_HASH(pc);
    Blk *b = blk_slot[i];
    if (b->pc == pc) return b;
    b = blk_slot[i ^ 1];
    return b->pc == pc ? b : &blk_none;
}

/* ---- the operations ----------------------------------------------------------------------------------------------------------------------
 * F: one that sets flags has a second form after it (with a 0) that does not, for when nothing looks at them. _RR rd, rs; _RI rd, x;
 * _SX rd from rs and x. Loads and stores: _X [rs + x], _P [rs]+, _S [sp + x]. J..: a conditional jump, S..: one with a delay slot, which only
 * notes whether it jumps (JT does, after the slot's instruction). ..C: the block it goes to is known, ..L: it is this one, a waiting loop. */
#define BLK_FLAGGED(F) \
    F(ADD_RR) F(ADD_RI) F(ADD_SX) F(SUB_RR) F(SUB_RI) F(SUB_SX) F(CMP_RR) F(CMP_RI) F(AND_RR) F(AND_RI) F(AND_SX) F(OR_RR) F(OR_RI) F(OR_SX) \
    F(XOR_RR) F(XOR_RI) F(XOR_SX) F(NOT_RR) F(NOT_I) F(SRL_R) F(SLL_R) F(SRA_R) F(SRL_I) F(SLL_I) F(SRA_I) F(RR_I) F(RL_I)
#define BLK_PLAIN(P) \
    P(MOV) P(LDI) P(SXB) P(ZXB) P(SXH) P(ZXH) P(LDALR) P(LDAHR) P(MLTH) P(MLTUH) P(MLTW) P(MLTUW) \
    P(LDB_X) P(LDB_P) P(LDB_S) P(LDUB_X) P(LDUB_P) P(LDUB_S) P(LDH_X) P(LDH_P) P(LDH_S) P(LDUH_X) P(LDUH_P) P(LDUH_S) P(LDW_X) P(LDW_P) P(LDW_S) \
    P(STB_X) P(STB_P) P(STB_S) P(STH_X) P(STH_P) P(STH_S) P(STW_X) P(STW_P) P(STW_S) P(BTST) P(BCLR) P(BSET) P(BNOT) \
    P(PUSH) P(POP) P(PUSHN) P(POPN) P(ADDSP) P(GETT) P(CALLR) P(CALLT) P(JPR) P(JPT) P(RET)
#define BLK_COND(C, S) \
    C(S, GT, fz != 0 && (int32_t)(fn ^ fv) >= 0) C(S, GE, (int32_t)(fn ^ fv) >= 0) C(S, LT, (int32_t)(fn ^ fv) < 0) \
    C(S, LE, fz == 0 || (int32_t)(fn ^ fv) < 0) C(S, UGT, fz != 0 && ca >= cb) C(S, UGE, ca >= cb) C(S, ULT, ca < cb) \
    C(S, ULE, fz == 0 || ca < cb) C(S, EQ, fz == 0) C(S, NE, fz != 0)
enum {
#define F(n) B_##n, B_##n##0,
    BLK_FLAGGED(F)
#undef F
#define P(n) B_##n,
    BLK_PLAIN(P)
#undef P
#define C(S, n, t) B_##S##n,
    BLK_COND(C, S)
    BLK_COND(C, J) B_JT, B_GO, B_CALL,
#undef C
#define C(S, n, t) B_##S##n##C,
    BLK_COND(C, J) B_JTC, B_GOC, B_CALLC,
#undef C
#define C(S, n, t) B_##S##n##L,
    BLK_COND(C, J) B_JTL,
#undef C
    B_OPS
};
#define BLK_CHAIN (B_JGTC - B_JGT)                    /* from a jump's operation to the one that knows its block */
#define BLK_AGAIN (B_JGTL - B_JGT)
enum { CC_GT, CC_GE, CC_LT, CC_LE, CC_UGT, CC_UGE, CC_ULT, CC_ULE, CC_EQ, CC_NE };
static const void *const *blk_labels;

/* A counting loop has just jumped back because `cc` held for x and y; x changes by `step` with every round. For how many more rounds does it
 * certainly hold? */
static uint32_t blk_rounds(uint32_t cc, uint32_t x, uint32_t y, int32_t step)
{
    const uint32_t by = step < 0 ? 0u - (uint32_t)step : (uint32_t)step;
    const int up = step > 0;
    switch (cc) {
    case CC_LE: return up ? (y - x) / by : (x - 0x80000000u) / by;
    case CC_LT: return up ? (y - x - 1) / by : (x - 0x80000000u) / by;
    case CC_GE: return up ? (0x7FFFFFFFu - x) / by : (x - y) / by;
    case CC_GT: return up ? (0x7FFFFFFFu - x) / by : (x - y - 1) / by;
    case CC_ULE: return up ? (y - x) / by : x / by;
    case CC_ULT: return up ? (y - x - 1) / by : x / by;
    case CC_UGE: return up ? (0xFFFFFFFFu - x) / by : (x - y) / by;
    case CC_UGT: return up ? (0xFFFFFFFFu - x) / by : (x - y - 1) / by;
    case CC_NE: return (up ? y - x - 1 : x - y - 1) / by;
    default: return 0;
    }
}

/* Runs blocks from b on, which has to fit. 1: it ended after something that may have changed more than memory (cpu_run looks at it,
 * after_other), 0: before a block that does not fit or is not there, 2: before an instruction that cpu_run has to do. Without an Emu: only
 * notes its labels. */
static __attribute__((noinline)) int IRAM_ATTR blk_run(Emu *e, Blk *b)
{
    static const void *const labels[] = {
#define F(n) &&L_##n, &&L_##n##0,
        BLK_FLAGGED(F)
#undef F
#define P(n) &&L_##n,
        BLK_PLAIN(P)
#undef P
#define C(S, n, t) &&L_##S##n,
        BLK_COND(C, S)
        BLK_COND(C, J) &&L_JT, &&L_GO, &&L_CALL,
#undef C
#define C(S, n, t) &&L_##S##n##C,
        BLK_COND(C, J) &&L_JTC, &&L_GOC, &&L_CALLC,
#undef C
#define C(S, n, t) &&L_##S##n##L,
        BLK_COND(C, J) &&L_JTL
#undef C
    };
    if (!e) { blk_labels = labels; return 0; }
    uint32_t *const r = e->r;
    uint8_t *const ram = e->a0ram;
    uint32_t cyc = blk_io.cyc, end = blk_io.end, fn = blk_io.fn, fz = blk_io.fz, fv = blk_io.fv, ca = blk_io.ca, cb = blk_io.cb;
    uint32_t a, c, v, pc, t = 0, count = 0;
    BlkOp *ip;
    const uint32_t slo = blk_ram_hi, sspan = RUN_WRITES_PLAIN(e) && slo < RUN_RAM ? RUN_RAM - slo : 0;   /* a store from slo on is just a store */
    const uint32_t irflag = e->dev.ir_mode_flag ? e->dev.ir_mode_flag : 0xFFFFFFFFu, cand = watch_cand;
    const uint32_t rbase = e->dev.rom_base, rlim = e->dev.rom_size - 3;
    const uint32_t tram = tm.on ? tm.ram : 0, trom16 = tm.on ? tm.rom : 0, trom32 = tm.on ? 2u * (1u + tm.rom) - 1u : 0;
    int why = 0;
    blk_gone = 0; blk_round.b = 0;
    goto enter;

#define D  r[ip->d]
#define S  r[ip->s]
#define X  ((uint32_t)ip->x)
#define NEXT do { ip++; goto *ip->op; } while (0)
    /* the exact time and place for something outside: `n` cycles of the RAM are in the block's cost for this instruction and have not passed */
#define EXACT(n) do { e->pc = b->pc + 2u * ip->at; e->cycles += (uint32_t)((cyc - ip->rem - (n)) - (uint32_t)e->cycles); } while (0)
#define BACK()   (cyc = (uint32_t)e->cycles + ip->rem)

enter:                                                /* b: the next block */
    if ((int32_t)(cyc + b->worst - end) > 0 || cand - b->pc < b->bytes) { pc = b->pc; goto leave; }
    cyc += b->cost; count += b->count;
    ip = b->op;
    goto *ip->op;

find:                                                 /* pc: where it goes on */
    { Blk *const n = blk_find(pc); if (n == &blk_none) goto leave; b = n; }
    goto enter;

resolve:                                              /* a jump that is taken for the first time */
    cyc += ip->s; pc = X;
    { Blk *const n = blk_find(pc); if (n == &blk_none) goto leave; ip->x = (uintptr_t)n; ip->op = labels[ip->d + (n == b && b->loop ? BLK_AGAIN : BLK_CHAIN)]; b = n; }
    goto enter;

again:                                                /* a waiting loop jumps back */
    cyc += ip->s;
    if (blk_round.b == b && blk_round.outside == blk_outside && count - blk_round.count == b->count) {   /* the round before was one like this */
        const uint32_t round = cyc - blk_round.cyc;
        const int32_t room = (int32_t)(end - cyc) - b->worst;                /* the last one that fits runs as always: it leaves the flags right */
        if (room >= (int32_t)round) {
            uint32_t n = (uint32_t)room / round;
            if (b->loop == LOOP_COUNTS) {
                const BlkOp *const k = ip + 2;                               /* (blk_loop) */
                const int32_t step = (int32_t)k[1].x;
                if (k->at != 0xFFu) { const uint32_t most = blk_rounds(k->at, r[k->d] + (uint32_t)(uintptr_t)k[1].op, k->s == 0xFFu ? (uint32_t)k->x : r[k->s], step); if (n > most) n = most; }
                r[k->d] += n * (uint32_t)step;
            }
            cyc += n * round; count += n * b->count; blk_counts[4] += n * b->count;
        }
    }
    blk_round.b = b; blk_round.outside = blk_outside; blk_round.cyc = cyc; blk_round.count = count;
    goto enter;

leave:
    blk_io.pc = pc; blk_io.cyc = cyc; blk_io.fn = fn; blk_io.fz = fz; blk_io.fv = fv; blk_io.ca = ca; blk_io.cb = cb; blk_io.count = count;
    return why;

    /* ---- arithmetic ---- */
#define ADD_OP(n, A, B) L_##n: a = A; c = B; v = a + c; D = v; fn = fz = v; fv = ~(a ^ c) & (a ^ v); ca = v; cb = a; NEXT; L_##n##0: D = A + B; NEXT;
#define SUB_OP(n, A, B) L_##n: a = A; c = B; v = a - c; D = v; fn = fz = v; fv = (a ^ c) & (a ^ v); ca = a; cb = c; NEXT; L_##n##0: D = A - B; NEXT;
#define CMP_OP(n, A, B) L_##n: a = A; c = B; v = a - c; fn = fz = v; fv = (a ^ c) & (a ^ v); ca = a; cb = c; NEXT; L_##n##0: NEXT;
#define LOG_OP(n, V)    L_##n: v = V; D = v; fn = fz = v; fv = 0; NEXT; L_##n##0: D = V; NEXT;
#define SFT_OP(n, V)    L_##n: v = V; D = v; fn = fz = v; NEXT; L_##n##0: D = V; NEXT;
    ADD_OP(ADD_RR, D, S) ADD_OP(ADD_RI, D, X) ADD_OP(ADD_SX, S, X)
    SUB_OP(SUB_RR, D, S) SUB_OP(SUB_RI, D, X) SUB_OP(SUB_SX, S, X)
    CMP_OP(CMP_RR, D, S) CMP_OP(CMP_RI, D, X)
    LOG_OP(AND_RR, D & S) LOG_OP(AND_RI, D & X) LOG_OP(AND_SX, S & X)
    LOG_OP(OR_RR, D | S) LOG_OP(OR_RI, D | X) LOG_OP(OR_SX, S | X)
    LOG_OP(XOR_RR, D ^ S) LOG_OP(XOR_RI, D ^ X) LOG_OP(XOR_SX, S ^ X)
    LOG_OP(NOT_RR, ~S) LOG_OP(NOT_I, X)
    SFT_OP(SRL_R, D >> (S & 31u)) SFT_OP(SLL_R, D << (S & 31u)) SFT_OP(SRA_R, (uint32_t)((int32_t)D >> (S & 31u)))
    SFT_OP(SRL_I, D >> X) SFT_OP(SLL_I, D << X) SFT_OP(SRA_I, (uint32_t)((int32_t)D >> X))
    SFT_OP(RR_I, D >> X | D << (32u - X)) SFT_OP(RL_I, D << X | D >> (32u - X))    /* (X 1 .. 15) */
L_MOV: D = S; NEXT;
L_LDI: D = X; NEXT;
L_SXB: D = (uint32_t)(int32_t)(int8_t)S; NEXT;
L_ZXB: D = S & 0xFFu; NEXT;
L_SXH: D = (uint32_t)(int32_t)(int16_t)S; NEXT;
L_ZXH: D = S & 0xFFFFu; NEXT;
L_LDALR: D = e->alr; NEXT;
L_LDAHR: D = e->ahr; NEXT;
L_MLTH:  e->alr = (uint32_t)((int32_t)(int16_t)D * (int32_t)(int16_t)S); NEXT;
L_MLTUH: e->alr = (D & 0xFFFFu) * (S & 0xFFFFu); NEXT;
L_MLTW:  { const int64_t p = (int64_t)(int32_t)D * (int32_t)S; e->alr = (uint32_t)p; e->ahr = (uint32_t)((uint64_t)p >> 32); } NEXT;
L_MLTUW: { const uint64_t p = (uint64_t)D * S; e->alr = (uint32_t)p; e->ahr = (uint32_t)(p >> 32); } NEXT;

    /* ---- loads ---- */
#define KIND(size, sgn, inc) ((size) | (sgn) << 3 | (inc) << 4)
#define LOAD_OPS(n, size, sgn, get) \
    L_##n##_X: a = S + X;     if (a < RUN_RAM) { D = (get); NEXT; } c = KIND(size, sgn, 0); goto load_other; \
    L_##n##_P: a = S;         if (a < RUN_RAM) { D = (get); S += size; NEXT; } c = KIND(size, sgn, size); goto load_other; \
    L_##n##_S: a = e->sp + X; if (a < RUN_RAM) { D = (get); NEXT; } c = KIND(size, sgn, 0); goto load_other;
    LOAD_OPS(LDB, 1, 1, (uint32_t)(int32_t)(int8_t)ram[a])
    LOAD_OPS(LDUB, 1, 0, ram[a])
    LOAD_OPS(LDH, 2, 1, (uint32_t)(int32_t)(int16_t)*(mem16 *)(ram + a))
    LOAD_OPS(LDUH, 2, 0, *(mem16 *)(ram + a))
    LOAD_OPS(LDW, 4, 0, *(mem32 *)(ram + a))
load_other:                                           /* c: its KIND */
    if (a - rbase < rlim && (a & ((c & 7u) - 1u)) == 0) {
        const uint8_t *const p = rom_ptr(e, a - rbase);
        if (c & 4u) { v = *(const mem32 *)p; cyc += trom32 - tram; }
        else if (c & 2u) { v = *(const mem16 *)p; cyc -= tram; if (trom16 && a - fetch_shadow_lo >= fetch_shadow_n) cyc += trom16; }
        else { v = *p; cyc += trom16 - tram; }
    } else {
        EXACT(tram); v = run_get(e, a, (int)(c & 7u)); BACK(); blk_outside++;
    }
    if (c & 8u) v = c & 1u ? (uint32_t)(int32_t)(int8_t)v : (uint32_t)(int32_t)(int16_t)v;
    D = v; S += c >> 4;
    NEXT;
L_BTST:                                               /* d: the bit */
    a = S + X;
    if (a < RUN_RAM) v = ram[a];
    else { EXACT(tram); v = run_get(e, a, 1); BACK(); blk_outside++; }
    fz = v & ip->d;
    NEXT;

    /* ---- stores ---- */
#define STORE_OPS(n, size, put, also) \
    L_##n##_X: a = S + X;     if (a - slo < sspan also) { put = D; NEXT; } v = D; c = KIND(size, 0, 0); goto store_other; \
    L_##n##_P: a = S;         if (a - slo < sspan also) { put = D; S += size; NEXT; } v = D; c = KIND(size, 0, size); goto store_other; \
    L_##n##_S: a = e->sp + X; if (a - slo < sspan also) { put = D; NEXT; } v = D; c = KIND(size, 0, 0); goto store_other;
    STORE_OPS(STB, 1, ram[a], && a != irflag)
    STORE_OPS(STH, 2, *(mem16 *)(ram + a), )
    STORE_OPS(STW, 4, *(mem32 *)(ram + a), )
store_other:
    EXACT(tram); run_put(e, a, v, (int)(c & 7u)); BACK();
    S += c >> 4;
stored:
    if (a < 0x10000u || a - e->dev.ivram_base < 0x8000u || a == e->dev.lcd_data_addr) {   /* memory or a pixel: nothing else can be new ... */
        if (!blk_gone) NEXT;                          /* ... but the code itself */
    } else {
        if (a - rbase < e->dev.rom_size) run33.len = 0;
        why = 1;
    }
    if (2u * ip->at == b->bytes) {                    /* the block's last, or in its jump's delay slot: the jump tells where it goes on */
        end = cyc - 0x100000u;                        /* (no block fits before that) */
        NEXT;
    }
    pc = b->pc + 2u * ip->at; cyc -= ip->rem;
    goto leave;
#define BIT_OPS(n, change) \
    L_##n: a = S + X; c = ip->d; \
        if (a - slo < sspan && a != irflag) { v = ram[a]; ram[a] = (uint8_t)(change); NEXT; } \
        EXACT(2 * tram); v = run_get(e, a, 1); run_put(e, a, (change), 1); BACK(); goto stored;
    BIT_OPS(BCLR, v & ~c)
    BIT_OPS(BSET, v | c)
    BIT_OPS(BNOT, v ^ c)

    /* ---- the stack ---- */
L_PUSH:
    a = e->sp - 4; e->sp = a; v = D;
    if (a - slo < sspan) { *(mem32 *)(ram + a) = v; NEXT; }
    c = KIND(4, 0, 0);
    goto store_other;
L_POP:
    a = e->sp;
    if (a < RUN_RAM) v = *(mem32 *)(ram + a);
    else { EXACT(tram); v = run_get(e, a, 4); BACK(); }
    e->sp = a + 4; D = v;
    NEXT;
L_PUSHN:                                              /* %r0 .. %rd; x: where it is, and the cycles before it */
    c = ip->d + 1u; a = e->sp;
    if (a - 4 * c - slo >= sspan || a > RUN_RAM + 3) goto before;
    do { a -= 4; c--; *(mem32 *)(ram + a) = r[c]; } while (c);
    e->sp = a;
    NEXT;
L_POPN:
    c = ip->d + 1u; a = e->sp;
    if (a >= RUN_RAM || a + 4 * c > RUN_RAM + 3) goto before;
    for (v = 0; v < c; v++, a += 4) r[v] = *(mem32 *)(ram + a);
    e->sp = a;
    NEXT;
before:                                               /* leave this one to cpu_run */
    pc = b->pc + 2u * (X & 0xFFu); cyc = cyc - b->cost + (X >> 8); why = 2;
    goto leave;
L_ADDSP: e->sp += X; NEXT;

    /* ---- jumps: x the address or the block, s the cycles a taken one has more, d its own operation ---- */
#define C(S, n, test) \
    L_S##n: t = (test); NEXT; \
    L_J##n: if (test) goto resolve; NEXT; \
    L_J##n##C: if (test) goto chained; NEXT; \
    L_J##n##L: if (test) goto again; NEXT;
    BLK_COND(C, S)
#undef C
L_JT:  if (t) goto resolve; NEXT;
L_JTC: if (t) goto chained; NEXT;
L_JTL: if (t) goto again; NEXT;
L_GO:  goto resolve;
chained:
    cyc += ip->s;
L_GOC:
    b = (Blk *)ip->x;
    goto enter;
#define PUSH_RETURN() do { \
        a = e->sp - 4; e->sp = a; v = (uint32_t)ip[1].x; \
        if (a - slo < sspan) *(mem32 *)(ram + a) = v; else { EXACT(tram); run_put(e, a, v, 4); BACK(); } } while (0)
L_CALL:
    PUSH_RETURN();
    goto resolve;
L_CALLC:
    PUSH_RETURN();
    b = (Blk *)ip->x;
    goto enter;
L_GETT: t = S; NEXT;                                  /* a jump through a register with a delay slot: read before the slot's instruction */
L_CALLR: t = S;
L_CALLT:
    PUSH_RETURN();
    pc = t;
    goto find;
L_JPR: t = S;
L_JPT: pc = t; goto find;
L_RET:
    a = e->sp;
    if (a < RUN_RAM) pc = *(mem32 *)(ram + a);
    else { EXACT(tram); pc = run_get(e, a, 4); BACK(); }
    e->sp = a + 4;
    goto find;
#undef D
#undef S
#undef X
#undef NEXT
#undef EXACT
#undef BACK
}

/* the most cycles an access outside the RAM can take (tm_acc) */
static uint32_t blk_dearest(void)
{
    uint32_t n = 2u * (1u + tm.rom) - 1u;
    if (tm.io > n) n = tm.io;
    if (tm.lcd > n) n = tm.lcd;
    return tm.other > n ? tm.other : n;
}

/* ---- making one -------------------------------------------------------------------------------------------------------------------------- */
typedef struct { uint8_t kind, d, s, at, cost, sets, uses, mem; uint32_t x; } BlkStep;   /* cost: the block's cycles up to and with it */
enum { FL_N = 1, FL_Z = 2, FL_V = 4, FL_C = 8, FL_ALL = 15 };
static __attribute__((noinline)) int watch_in_table(uint32_t pc)
{
    for (uint32_t s = watch_slot(pc); watch_table[s] != WATCH_NONE; s = (s + 1) & (WATCH_SLOTS - 1)) if (watch_table[s] == pc) return 1;
    return 0;
}

/* One instruction at the host's *p, not a jump: its step into st, and how many halfwords it has (0: cpu_run has to do it). A nop has kind
 * B_OPS. *cyc: its cycles beyond the fetches with the timing model on, *accesses: how often it reads or writes. */
static int blk_step(const uint8_t *p, const uint8_t *stop, BlkStep *st, uint32_t *cyc, uint32_t *accesses)
{
    uint32_t hw = *(const mem16 *)p, e0 = 0, e1 = 0, en = 0, x = 0, n = 1;
    for (; (hw >> 13) == 6; n++) {
        if (en == 2 || p + 2 * n >= stop) return 0;
        if (en++) e1 = hw & 0x1FFFu; else e0 = hw & 0x1FFFu;
        hw = *(const mem16 *)(p + 2 * n);
    }
    const uint32_t top = hw >> 8, rs = hw >> 4 & 15u, rd = hw & 15u, imm6 = hw >> 4 & 63u, simm6 = (uint32_t)((int32_t)(hw << 22) >> 26);
    if (hw < 0x2000u || hw >= 0xC000u) {              /* what is left of class 0: nop, push, pop, pushn, popn */
        if (en || hw >= 0x0300u) return 0;
        st->d = (uint8_t)rd; st->s = 0; st->x = 0; st->sets = st->uses = 0; *accesses = 1; *cyc = 1;
        if (hw < 0x10u) { st->kind = B_OPS; *accesses = *cyc = 0; return 1; }
        if (hw >> 4 == 0x01) { st->kind = B_PUSH; return 1; }
        if (hw >> 4 == 0x05) { st->kind = B_POP; return 1; }
        *accesses = *cyc = rd + 1;
        if (hw >> 4 == 0x20) { st->kind = B_PUSHN; return 1; }
        if (hw >> 4 == 0x24) { st->kind = B_POPN; return 1; }
        return 0;
    }
    if (en == 1) {                                    /* the operand the ext words make, as in run.h */
        if (hw >= 0x6000u) { x = e0 << 6 | imm6; if (hw >= 0x6800u) x = (x ^ 0x40000u) - 0x40000u; }
        else if (hw >= 0x4000u) x = e0 << 6 | imm6;
        else x = e0;
        if (hw >= 0xA000u) x = e0;
    } else if (en == 2) {
        if (hw >= 0xA000u) x = e0 << 13 | e1;
        else if (hw >= 0x4000u) x = e0 << 19 | e1 << 6 | imm6;
        else x = e0 << 13 | e1;
    }
    st->d = (uint8_t)rd; st->s = (uint8_t)rs; st->sets = st->uses = 0; *cyc = 0; *accesses = 0;
    if (hw < 0x4000u) {                               /* registers */
        static const uint8_t ALU[8] = {B_ADD_RR, B_SUB_RR, B_CMP_RR, B_MOV, B_AND_RR, B_OR_RR, B_XOR_RR, B_NOT_RR};
        const uint32_t what = hw >> 10 & 7u, form = hw >> 8 & 3u;
        if (form < 2) {                               /* loads and stores: ld.b, ld.ub, ld.h, ld.uh, ld.w, st.b, st.h, st.w */
            if (form == 1 && en) return 0;
            st->kind = (uint8_t)(B_LDB_X + 3 * what + form); st->x = x; *accesses = 1; *cyc = form == 1 || en;
            return (int)n;
        }
        if (form == 2) {
            st->kind = ALU[what]; st->x = x; st->sets = what == 3 ? 0 : what < 3 ? FL_ALL : FL_N | FL_Z | FL_V;
            if (en) {
                if (what == 3 || what == 7) return 0;
                st->kind = (uint8_t)(what == 2 ? B_CMP_RI : ALU[what] + 4);   /* _SX: two forms further, each with its 0 */
                if (what == 2) st->d = (uint8_t)rs;
            }
            return (int)n;
        }
        if (en || what > 3) return 0;                 /* shifts by 16 .. 31 */
        st->kind = what == 0 ? B_SRL_I : what == 2 ? B_SRA_I : B_SLL_I; st->x = rs + 16u; st->sets = FL_N | FL_Z;
        return 1;
    }
    if (hw < 0x6000u) {                               /* [%sp + x] */
        const uint32_t what = hw >> 10 & 7u;
        static const uint8_t SHIFT[8] = {0, 0, 1, 1, 2, 0, 1, 2};
        st->kind = (uint8_t)(B_LDB_S + 3 * what); st->x = en ? x : imm6 << SHIFT[what]; *accesses = 1; *cyc = 1;
        return (int)n;
    }
    if (hw < 0x8000u) {                               /* rd, imm6 */
        static const uint8_t ALU[8] = {B_ADD_RI, B_SUB_RI, B_CMP_RI, B_LDI, B_AND_RI, B_OR_RI, B_XOR_RI, B_NOT_I};
        const uint32_t what = hw >> 10 & 7u;
        st->kind = ALU[what]; st->x = en ? x : what < 2 ? imm6 : simm6; st->sets = what == 3 ? 0 : what < 3 ? FL_ALL : FL_N | FL_Z | FL_V;
        if (what == 7) st->x = ~st->x;
        return (int)n;
    }
    if (hw < 0xA000u) {                               /* sp, shifts */
        if (en) return 0;
        if (hw < 0x8800u) { const uint32_t by = (hw & 0x3FFu) * 4; st->kind = B_ADDSP; st->x = hw < 0x8400u ? by : 0u - by; return 1; }
        const uint32_t shift = top - 0x88u, by_reg = shift & 3u;
        static const uint8_t KIND_OF[6] = {B_SRL_I, B_SLL_I, B_SRA_I, B_SLL_I, B_RR_I, B_RL_I};
        st->kind = KIND_OF[shift >> 2]; st->x = rs; st->sets = FL_N | FL_Z;
        if (by_reg) {
            if (top == 0x92u || top >= 0x99u) return 0;
            st->kind = (uint8_t)(st->kind - B_SRL_I + B_SRL_R);
        } else if (top >= 0x98u && rs == 0) { st->kind = B_RR_I; return 0; }
        return 1;
    }
    st->x = x;                                        /* class 5 */
    if (en && top != 0xA8u && top != 0xACu && top != 0xB0u && top != 0xB4u) return 0;
    switch (top) {
    case 0xA1: st->kind = B_SXB; return 1;
    case 0xA5: st->kind = B_ZXB; return 1;
    case 0xA9: st->kind = B_SXH; return 1;
    case 0xAD: st->kind = B_ZXH; return 1;
    case 0xA2: st->kind = B_MLTH; *cyc = 4; return 1;
    case 0xA6: st->kind = B_MLTUH; *cyc = 4; return 1;
    case 0xAA: st->kind = B_MLTW; *cyc = 6; return 1;
    case 0xAE: st->kind = B_MLTUW; *cyc = 6; return 1;
    case 0xA4: if (rs != 2 && rs != 3) return 0; st->kind = rs == 2 ? B_LDALR : B_LDAHR; *cyc = rs - 1; return 1;
    case 0xA8: st->kind = B_BTST; st->sets = FL_Z; st->d = (uint8_t)(1u << (hw & 7u)); *accesses = 1; *cyc = en ? 2 : 1; return (int)n;
    case 0xAC: case 0xB0: case 0xB4:
        st->kind = top == 0xAC ? B_BCLR : top == 0xB0 ? B_BSET : B_BNOT; st->d = (uint8_t)(1u << (hw & 7u)); *accesses = 2; *cyc = en ? 3 : 2; return (int)n;
    default: return 0;
    }
}

/* Is this block, whose last two steps are a conditional jump to its own start and what comes after it, a waiting loop? For one that counts:
 * k[0]: d the counter, at the condition (CC_.., 0xFF: it does not depend on the counter), s the register it is compared with (0xFF: x);
 * k[1]: x the step, op what to add to the counter after a round for the number that was compared. */
static __attribute__((noinline)) int blk_loop(const BlkStep *st, uint32_t n, const uint8_t *uses, BlkOp *k)
{
    static const uint8_t SWAPPED[10] = {CC_LT, CC_LE, CC_GT, CC_GE, CC_ULT, CC_ULE, CC_UGT, CC_UGE, CC_EQ, CC_NE};
    const uint32_t jump = n - 2;
    uint32_t cc = 0xFF, writes = 0, first_read = 0, setter = 0xFF, writer = 0xFF, times[16] = {0};
    if (st[jump].kind != B_JT) cc = st[jump].kind - B_JGT;
    for (uint32_t i = 0; i < jump; i++) {
        const BlkStep *const q = &st[i];
        const uint32_t kind = q->kind, D = 1u << (q->d & 15u), S = 1u << (q->s & 15u);   /* (a BTST's d is a bit, not a register) */
        uint32_t reads, sets_reg = D;
        if (kind >= B_SGT && kind <= B_SNE) { cc = kind - B_SGT; continue; }
        switch (kind) {
        case B_LDB_X: case B_LDUB_X: case B_LDH_X: case B_LDUH_X: case B_LDW_X: case B_MOV: case B_SXB: case B_ZXB: case B_SXH: case B_ZXH:
        case B_ADD_SX: case B_SUB_SX: case B_AND_SX: case B_OR_SX: case B_XOR_SX: case B_NOT_RR: reads = S; break;
        case B_LDB_S: case B_LDUB_S: case B_LDH_S: case B_LDUH_S: case B_LDW_S: case B_LDI: case B_NOT_I: case B_LDALR: case B_LDAHR: reads = 0; break;
        case B_BTST: reads = S; sets_reg = 0; break;
        case B_CMP_RR: reads = D | S; sets_reg = 0; break;
        case B_CMP_RI: reads = D; sets_reg = 0; break;
        case B_ADD_RI: case B_SUB_RI: case B_AND_RI: case B_OR_RI: case B_XOR_RI: case B_SRL_I: case B_SLL_I: case B_SRA_I: case B_RR_I: case B_RL_I: reads = D; break;
        case B_ADD_RR: case B_SUB_RR: case B_AND_RR: case B_OR_RR: case B_XOR_RR: case B_SRL_R: case B_SLL_R: case B_SRA_R: reads = D | S; break;
        default: return LOOP_NONE;
        }
        first_read |= reads & ~writes; writes |= sets_reg;
        if (sets_reg) times[q->d]++;
        if (q->sets && cc == 0xFF) setter = i;        /* (with a delay slot: the last one before the test) */
        if (st[jump].kind != B_JT && q->sets) setter = i;
    }
    const uint32_t carried = first_read & writes;     /* what a round finds and changes */
    if (!carried) return LOOP_STILL;
    if (carried & (carried - 1) || cc == 0xFF) return LOOP_NONE;
    uint32_t c = 0;
    while (!(carried >> c & 1)) c++;
    if (times[c] != 1) return LOOP_NONE;
    k[0].x = 0; k[0].d = (uint8_t)c; k[0].s = 0xFF; k[0].at = 0xFF; k[0].rem = 0; k[0].op = 0; k[1] = k[0];
    int seen_setter = 0;
    for (uint32_t i = 0; i < jump; i++) {             /* the counter: changed by a fixed step, and looked at by the comparison at most */
        const BlkStep *const q = &st[i];
        if (q->kind >= B_SGT && q->kind <= B_SNE) continue;
        const int left = q->d == c, right = q->s == c;
        if ((q->kind == B_ADD_RI || q->kind == B_SUB_RI) && left) {
            if (!q->x) return LOOP_NONE;
            writer = i; k[1].x = q->kind == B_ADD_RI ? q->x : 0u - q->x;
            if (i == setter) {                        /* its own flags are tested */
                if (q->kind == B_ADD_RI) { if (cc != CC_NE) return LOOP_NONE; k[0].at = CC_NE; k[0].x = 0; }
                else { k[0].at = (uint8_t)cc; k[0].x = q->x; k[1].op = (const void *)(uintptr_t)q->x; }
                seen_setter = 1;
            }
        } else if (q->kind == B_CMP_RR && (left || right)) {
            const uint32_t other = left ? q->s : q->d;
            if (i != setter || left == right || (writes >> other & 1)) return LOOP_NONE;
            k[0].at = left ? (uint8_t)cc : SWAPPED[cc]; k[0].s = (uint8_t)other; seen_setter = 1;
            if (writer == 0xFF) k[1].op = (const void *)(uintptr_t)1;   /* (compared before it is changed: see below) */
        } else if (q->kind == B_CMP_RI && left) {
            if (i != setter) return LOOP_NONE;
            k[0].at = (uint8_t)cc; k[0].x = q->x; seen_setter = 1;
            if (writer == 0xFF) k[1].op = (const void *)(uintptr_t)1;
        } else {
            uint32_t reads_s = 1;                     /* does anything else read it? */
            switch (q->kind) {
            case B_LDB_S: case B_LDUB_S: case B_LDH_S: case B_LDUH_S: case B_LDW_S: case B_LDI: case B_NOT_I: case B_LDALR: case B_LDAHR: case B_CMP_RI:
            case B_ADD_RI: case B_SUB_RI: case B_AND_RI: case B_OR_RI: case B_XOR_RI: case B_SRL_I: case B_SLL_I: case B_SRA_I: case B_RR_I: case B_RL_I: reads_s = 0; break;
            default: break;
            }
            if (left || (reads_s && right)) return LOOP_NONE;
        }
    }
    if (writer == 0xFF || setter == 0xFF || (st[setter].sets & uses[cc]) != uses[cc]) return LOOP_NONE;
    if (seen_setter && st[setter].kind != B_ADD_RI && st[setter].kind != B_SUB_RI && k[1].op) k[1].op = (const void *)(uintptr_t)(0u - (uint32_t)k[1].x);
    return LOOP_COUNTS;
}

/* The block at pc, out of cpu_run's code window (win + pc, up to `hi`). blk_none: there is no memory for blocks. */
static __attribute__((noinline)) Blk *blk_make(Emu *e, const uint8_t *win, uint32_t pc, uint32_t hi, uint32_t fetch)
{
    static const uint8_t USES[10] = {FL_Z | FL_N | FL_V, FL_N | FL_V, FL_N | FL_V, FL_Z | FL_N | FL_V, FL_Z | FL_C, FL_C, FL_C, FL_Z | FL_C, FL_Z, FL_Z};
    BlkStep st[BLK_MAX_OPS + 6];
    const uint32_t on = tm.on != 0, tram = on ? tm.ram : 0, start = pc;
    const int in_ram = pc - e->dev.a0ram_base < e->dev.a0ram_size;
    uint32_t n = 0, cost = 0, count = 0, accesses = 0, more, acc;
    int done = 0;
    if (!blk_pool) return &blk_none;
    if (!blk_labels) blk_run(0, 0);
    if (in_ram ? pc >= 0x2000u : pc - e->dev.rom_base >= e->dev.rom_size) goto none;   /* code on the stack comes and goes; the other memories' writes are not watched */
#define STEP(k, r1, r2, v) do { BlkStep *const q = &st[n++]; q->kind = (uint8_t)(k); q->d = (uint8_t)(r1); q->s = (uint8_t)(r2); q->x = (v); q->sets = q->uses = 0; \
        q->mem = 0; q->at = (uint8_t)((pc - start) / 2); q->cost = (uint8_t)cost; } while (0)
    while (!done) {
        /* room for an instruction with two ext words, and a jump with its delay slot */
        if (n >= BLK_MAX_OPS || pc - start > 200u || cost > 150u || pc + 10 > hi) break;
        if (pc != start && watch_in_table(pc)) break;
        const uint8_t *p = win + pc;
        uint32_t hw = *(const mem16 *)p, e0 = 0, e1 = 0, en = 0, len = 2;
        while ((hw >> 13) == 6 && en < 2) { if (en++) e1 = hw & 0x1FFFu; else e0 = hw & 0x1FFFu; hw = *(const mem16 *)(p + len); len += 2; }
        const uint32_t top = hw >> 8;
        const int jump = top >= 0x08u && top < 0x20u, by_reg = (top == 0x06u || top == 0x07u) && !en && ((hw & 0xF0u) == 0x00u || (hw & 0xF0u) == 0x40u || (hw & 0xF0u) == 0x80u);
        if (!jump && !by_reg) {
            BlkStep *const q = &st[n];
            const int k = blk_step(p, win + hi, q, &more, &acc);
            if (!k) break;
            const uint32_t before = cost, from = (pc - start) / 2;
            pc += 2u * (uint32_t)k; cost += (uint32_t)k * fetch + (on ? more : 0) + acc * tram; accesses += acc; count++;
            if (q->kind == B_OPS) continue;           /* a nop: only its time */
            if (q->kind == B_PUSHN || q->kind == B_POPN) q->x = from | before << 8;
            q->at = (uint8_t)((pc - start) / 2); q->cost = (uint8_t)cost; q->mem = (uint8_t)acc; n++;
            continue;
        }
        /* a jump: with the instruction in its delay slot, if it has one */
        BlkStep slot;
        const uint32_t delayed = top & 1u, at = pc;
        uint32_t slot_cost = 0;
        slot.kind = B_OPS;
        if (delayed) {
            const uint16_t sh = *(const mem16 *)(p + len);
            if ((sh >> 13) == 6 || (sh >= 0x0300u && sh < 0x2000u) || !blk_step(p + len, win + hi, &slot, &more, &acc) || slot.kind == B_PUSHN || slot.kind == B_POPN) break;
            slot_cost = fetch + (on ? more : 0) + acc * tram; accesses += acc; count++;
        }
        count++; done = 1;
        uint32_t x = (uint32_t)(int32_t)(int8_t)hw * 2u;
        if (en == 1) x = ((e0 ^ 0x1000u) - 0x1000u) << 9 | (hw & 0xFFu) << 1;
        else if (en == 2) x = (e0 & 0x1FF8u) << 19 | e1 << 9 | (hw & 0xFFu) << 1;
        pc += len; x += pc - 2;
        cost += len / 2 * fetch;
#define SLOT() do { if (delayed) { pc += 2; cost += slot_cost; if (slot.kind != B_OPS) { STEP(slot.kind, slot.d, slot.s, slot.x); st[n - 1].sets = slot.sets; } } } while (0)
        if (by_reg) {
            const uint32_t way = hw & 0xF0u, rb = hw & 15u;
            if (way == 0x40u) {                       /* ret */
                cost += (delayed ? 2 : 3) * on; SLOT(); accesses++; cost += tram; STEP(B_RET, 0, 0, 0);
            } else {
                const int call = way == 0;
                cost += (call ? delayed ? 2 : 3 : delayed ? 1 : 2) * on;
                if (delayed) STEP(B_GETT, 0, rb, 0);
                SLOT();
                if (call) { accesses++; cost += tram; }
                STEP(call ? delayed ? B_CALLT : B_CALLR : delayed ? B_JPT : B_JPR, 0, rb, 0);
                if (call) STEP(B_GO, B_GO, 0, pc);    /* (never run: the return address) */
            }
        } else {
            const uint32_t cc = (top >> 1) - 4u;      /* gt ge lt le ugt uge ult ule eq ne call jp */
            if (cc < 10) {
                cost += on;
                if (delayed) { STEP(B_SGT + cc, 0, 0, 0); st[n - 1].uses = USES[cc]; SLOT(); STEP(B_JT, B_JT, 0, x); }
                else { STEP(B_JGT + cc, B_JGT + cc, on, x); st[n - 1].uses = USES[cc]; }
                STEP(B_GO, B_GO, 0, pc);
            } else if (cc == 10) {
                cost += (delayed ? 2 : 3) * on; SLOT(); accesses++; cost += tram;
                STEP(B_CALL, B_CALL, 0, x); STEP(B_GO, B_GO, 0, pc);
            } else {
                cost += (delayed ? 1 : 2) * on; SLOT(); STEP(B_GO, B_GO, 0, x);
            }
        }
        if (cost > 255u) { n = 0; break; }            /* (cannot be: see the limits above) */
        (void)at;
    }
    if (!done) {
        if (!count || cost > 255u) n = 0; else STEP(B_GO, B_GO, 0, pc);   /* what comes here is not for a block */
    }
none:;
    BlkOp waits[2];                                   /* what blk_loop finds out about a loop that waits */
    int loop = LOOP_NONE;
    if (done && n >= 3 && st[n - 2].x == start && (st[n - 2].kind == B_JT || (st[n - 2].kind >= B_JGT && st[n - 2].kind <= B_JNE))) loop = blk_loop(st, n, USES, waits);
    const uint32_t size = (sizeof(Blk) + (n + (loop == LOOP_COUNTS ? 2 : 0)) * sizeof(BlkOp) + sizeof(void *) - 1) & ~(uint32_t)(sizeof(void *) - 1);
    if (blk_used + size > blk_size) { cpu_blocks_drop(); if (size > blk_size) return &blk_none; }
    Blk *const b = (Blk *)(blk_pool + blk_used);
    blk_used += size; blk_counts[0]++;
    b->pc = start; b->count = (uint8_t)count; b->cost = (uint8_t)cost; b->loop = (uint8_t)loop;
    if (!n) { b->worst = BLK_NEVER; b->cost = b->bytes = 0; b->count = 0; }
    else {
        const uint32_t dearest = blk_dearest(), dear = on && dearest > tram ? dearest - tram : 0;
        b->worst = (uint16_t)(cost + accesses * dear + on); b->bytes = (uint8_t)(pc - start);
        /* flags: from the end back, which ones does anything still look at? After a store the block can end, and all of them count */
        uint32_t live = FL_ALL;
        for (uint32_t i = n; i--;) {
            BlkStep *const q = &st[i];
            if (q->sets && q->kind < B_MOV && !(q->sets & live)) q->kind++;   /* the form without */
            live = (live & ~(uint32_t)q->sets) | q->uses;
            if (q->kind >= B_STB_X && q->kind <= B_POPN) live = FL_ALL;
        }
        for (uint32_t i = 0; i < n; i++) {
            const BlkStep *const q = &st[i]; BlkOp *const o = &b->op[i];
            o->op = blk_labels[q->kind]; o->x = q->x; o->d = q->d; o->s = q->s; o->at = q->at; o->rem = (uint8_t)(cost - q->cost);
        }
        if (loop == LOOP_COUNTS) memcpy(b->op + n, waits, sizeof waits);
        if (in_ram) {
            if (!blk_ram_hi || start < blk_ram_lo) blk_ram_lo = start;
            if (pc > blk_ram_hi) blk_ram_hi = pc;
        }
    }
    const uint32_t i = BLK_HASH(start);
    blk_slot[blk_slot[i] == &blk_none || blk_slot[i]->pc == start || blk_slot[i ^ 1] != &blk_none ? i : i ^ 1] = b;
    return b;
#undef STEP
#undef SLOT
}

/* A write to the game's RAM below blk_ram_hi: is it the code of a block? */
void blk_ram_written(uint32_t at, uint32_t size)
{
    if (at + size > blk_ram_lo && at < blk_ram_hi) cpu_blocks_drop();
}

#endif
