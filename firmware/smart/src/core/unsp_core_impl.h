/* u'nSP 2.0 interpreter. See unsp_core.h. Semantics follow MAME's unsp core (GPL-2.0+). */
#include "unsp_core.h"
#include <string.h>

#ifndef UNSP_INL
#define UNSP_INL            /* the ESP32 build forces the interpreter's helpers inline: Xtensa register-window spills make nested calls very expensive */
#endif
#ifndef UNSP_FAST_ALLOC
#include <stdlib.h>
#define UNSP_FAST_ALLOC(n) malloc(n)
#endif
#ifndef UNSP_HOT
#define UNSP_HOT          /* the ESP32 build puts the interpreter's functions in IRAM (its code is bigger than the instruction cache) */
#endif
#ifndef UNSP_IRAM
#define UNSP_IRAM
#endif
#define SR c->r[U_SR]
#define PCR c->r[U_PC]

#ifndef UNSP_RD            /* a host that compiles its memory system into the same file can inline it here (the ESP32 build) */
#define UNSP_RD(c, a) ((c)->rd((c), (a)))
#define UNSP_WR(c, a, v) ((c)->wr((c), (a), (v)))
#endif
#ifdef UNSP_FASTVERIFY
void fv_log(uint32_t tagged, uint16_t v);
static inline uint16_t rd16(UnspCore *c, uint32_t a) { uint32_t aa = a & 0x3fffffu; uint16_t v = UNSP_RD(c, aa); fv_log(aa, v); return v; }
static inline void wr16(UnspCore *c, uint32_t a, uint16_t v) { uint32_t aa = a & 0x3fffffu; fv_log(aa | 0x80000000u, v); UNSP_WR(c, aa, v); }
#else
static inline uint16_t rd16(UnspCore *c, uint32_t a) { return UNSP_RD(c, a & 0x3fffffu); }
static inline void wr16(UnspCore *c, uint32_t a, uint16_t v) { UNSP_WR(c, a & 0x3fffffu, v); }
#endif
#ifdef UNSP_TRVERIFY
uint32_t tr_rd_log(UnspCore *c, uint32_t a); void tr_wr_log(UnspCore *c, uint32_t a, uint32_t v, uint32_t mask);
#define TR_RD(c, a) tr_rd_log(c, a)
#define TR_WR(c, a, v) tr_wr_log(c, a, v, 0xffff)
#else
#define TR_RD(c, a) UNSP_RD(c, a)
#define TR_WR(c, a, v) UNSP_WR(c, a, v)
#endif
#include "unsp_tr.h"
static inline uint32_t LPC(UnspCore *c) { return ((SR & 0x3f) << 16) | (PCR & 0xffff); }
static inline void add_lpc(UnspCore *c, int32_t off)
{
    if (off == 1) {                                                /* the common case: the 16-bit pc only carries into the page bits when it wraps */
        uint32_t p = (PCR & 0xffff) + 1;
        if (__builtin_expect(p < 0x10000, 1)) { PCR = p; return; }
    }
    uint32_t lpc = LPC(c) + (uint32_t)off;
    PCR = lpc & 0xffff; SR = (SR & 0xffc0) | ((lpc >> 16) & 0x3f);
}
static inline uint32_t LREG_I(UnspCore *c, int reg) { return ((SR << 6) & 0x3f0000u) | (c->r[reg] & 0xffff); }
static inline uint16_t get_ds(UnspCore *c) { return (SR >> 10) & 0x3f; }
static inline void set_ds(UnspCore *c, uint16_t ds) { SR = (SR & 0x03ff) | ((uint32_t)(ds & 0x3f) << 10); }

static UNSP_HOT void unknown(UnspCore *c, uint16_t op)
{
    c->unknown_n++;
    if (c->on_unknown) c->on_unknown(c, op, ((SR & 0x3f) << 16) | (PCR & 0xffff));
}

static UNSP_HOT UNSP_INL void update_nzsc(UnspCore *c, uint32_t value, uint16_t r0, uint16_t r1)
{
    SR &= ~(U_N | U_Z | U_S | U_C);
    if (((value >> 16) & 1) != (((uint32_t)(r0 ^ r1) >> 15) & 1)) SR |= U_S;
    if ((value >> 15) & 1) SR |= U_N;
    if ((uint16_t)value == 0) SR |= U_Z;
    if ((value >> 16) & 1) SR |= U_C;
}
static UNSP_HOT UNSP_INL void update_nz(UnspCore *c, uint32_t value)
{
    SR &= ~(U_N | U_Z);
    if (value & 0x8000) SR |= U_N;
    if ((uint16_t)value == 0) SR |= U_Z;
}
static UNSP_HOT UNSP_INL void push(UnspCore *c, uint32_t value, int reg)
{
    wr16(c, c->r[reg] & 0xffff, (uint16_t)value);
    c->r[reg] = (uint16_t)(c->r[reg] - 1);
}
static UNSP_HOT UNSP_INL uint16_t pop(UnspCore *c, int reg)
{
    c->r[reg] = (uint16_t)(c->r[reg] + 1);
    return rd16(c, c->r[reg] & 0xffff);
}

static UNSP_HOT UNSP_INL uint16_t get_fr(UnspCore *c)
{
    uint16_t fr = (uint16_t)(c->aq << 14);
    fr |= c->bnk << 13; fr |= c->fra << 12; fr |= c->fir_move << 11; fr |= c->sb << 7;
    fr |= c->enable_fiq << 6; fr |= c->enable_irq << 5; fr |= c->ine << 4; fr |= c->pri;
    return fr;
}
static UNSP_HOT UNSP_INL void swap_bank(UnspCore *c)
{
    for (int i = 0; i < 4; i++) { uint32_t t = c->r[U_R1 + i]; c->r[U_R1 + i] = c->secbank[i]; c->secbank[i] = t; }
}
static UNSP_HOT UNSP_INL void set_fr(UnspCore *c, uint16_t fr)
{
    c->aq = (fr >> 14) & 1;
    uint32_t old = c->bnk; c->bnk = (fr >> 13) & 1;
    if (c->bnk != old) swap_bank(c);
    c->fra = (fr >> 12) & 1; c->fir_move = (fr >> 11) & 1; c->sb = (fr >> 7) & 0xf;
    c->enable_fiq = (fr >> 6) & 1; c->enable_irq = (fr >> 5) & 1; c->ine = (fr >> 4) & 1; c->pri = fr & 0xf;
}

UNSP_HOT void unsp_reset(UnspCore *c)
{
    for (int i = 0; i < 16; i++) c->r[i] = i < 8 ? 0 : 0xdeadbeefu;
    PCR = rd16(c, c->vectorbase + 7);
    c->enable_irq = c->enable_fiq = 0; c->fir_move = 1; c->sb = 0; c->aq = 0; c->fra = 0; c->bnk = 0; c->ine = 0; c->pri = 8;
    c->fiq = c->irq = c->sirq = 0; c->divq_bit = 0xffffffffu; memset(c->secbank, 0, sizeof c->secbank);
}

UNSP_HOT void unsp_irq_line(UnspCore *c, int line, int state)
{
    if (state) c->sirq |= 1u << line; else c->sirq &= ~(1u << line);
}

static UNSP_HOT void trigger_fiq(UnspCore *c)
{
    if (!c->enable_fiq || c->fiq) return;
    c->fiq = 1;
    push(c, PCR, U_SP); push(c, SR, U_SP);
    PCR = rd16(c, c->vectorbase + 6); SR = 0;
}
static UNSP_HOT void trigger_irq(UnspCore *c, int line)
{
    if ((c->ine == 0 && c->irq == 1) || c->pri <= (uint32_t)line || !c->enable_irq) return;
    c->irq = 1;
    push(c, PCR, U_SP); push(c, SR, U_SP);
    if (c->ine) push(c, get_fr(c), U_SP);
    if (c->ine) c->pri = line;
    PCR = rd16(c, c->vectorbase + 8 + line); SR = 0;
}
static UNSP_HOT void check_irqs(UnspCore *c)
{
    if (!c->sirq) return;
    int hi = -1;
    for (int i = 0; i <= 8; i++) if ((c->sirq >> i) & 1) { hi = i; break; }
    if (hi == 0) trigger_fiq(c); else trigger_irq(c, hi - 1);
}

/* is a pending interrupt line one the CPU would take right now (enabled, priority ok)? a pending but masked line must not stop the host's loop skipping */
int unsp_irq_takeable(UnspCore *c)
{
    if (!c->sirq) return 0;
    int hi = -1;
    for (int i = 0; i <= 8; i++) if ((c->sirq >> i) & 1) { hi = i; break; }
    if (hi == 0) return c->enable_fiq && !c->fiq;
    int line = hi - 1;
    return !((c->ine == 0 && c->irq == 1) || c->pri <= (uint32_t)line || !c->enable_irq);
}
/* ---- ALU ---- */
static UNSP_HOT UNSP_INL int basic_alu(UnspCore *c, unsigned op0, uint32_t *lres, uint16_t *r0, uint16_t *r1, uint32_t *r2, int update)
{
    switch (op0) {
    case 0x00: *lres = *r0 + *r1; if (update) update_nzsc(c, *lres, *r0, *r1); break;
    case 0x01: { uint32_t cy = (SR & U_C) ? 1 : 0; *lres = *r0 + *r1 + cy; if (update) update_nzsc(c, *lres, *r0, *r1); break; }
    case 0x02: *lres = *r0 + (uint16_t)(~*r1) + 1u; if (update) update_nzsc(c, *lres, *r0, (uint16_t)~*r1); break;
    case 0x03: { uint32_t cy = (SR & U_C) ? 1 : 0; *lres = *r0 + (uint16_t)(~*r1) + cy; if (update) update_nzsc(c, *lres, *r0, (uint16_t)~*r1); break; }
    case 0x04: *lres = *r0 + (uint16_t)(~*r1) + 1u; if (update) update_nzsc(c, *lres, *r0, (uint16_t)~*r1); return 0;
    case 0x06: *lres = (uint32_t)(-(int32_t)*r1); if (update) update_nz(c, *lres); break;
    case 0x08: *lres = *r0 ^ *r1; if (update) update_nz(c, *lres); break;
    case 0x09: *lres = *r1; if (update) update_nz(c, *lres); break;
    case 0x0a: *lres = *r0 | *r1; if (update) update_nz(c, *lres); break;
    case 0x0b: *lres = *r0 & *r1; if (update) update_nz(c, *lres); break;
    case 0x0c: *lres = *r0 & *r1; if (update) update_nz(c, *lres); return 0;
    case 0x0d: wr16(c, *r2, *r0); return 0;
    default: return 0;
    }
    return 1;
}

static UNSP_HOT UNSP_INL void execute_remaining(UnspCore *c, uint16_t op)
{
    uint32_t lres = 0; uint16_t r0 = 0, r1 = 0; uint32_t r2 = 0;
    unsigned op0 = (op >> 12) & 15, opa = (op >> 9) & 7, op1 = (op >> 6) & 7, opn = (op >> 3) & 7, opb = op & 7;
    unsigned lower = (op1 << 4) | op0;
    if (lower == 0x2d) {                                         /* push */
        unsigned n = opn, r = opa; c->cycles += 4 + 2 * n;
        while (n--) { push(c, c->r[r], opb); r--; }
        return;
    } else if (lower == 0x29) {
        if (op == 0x9a98) {                                      /* reti */
            c->cycles += 8;
            if (c->ine) set_fr(c, pop(c, U_SP));
            SR = pop(c, U_SP); PCR = pop(c, U_SP);
            if (c->fiq) c->fiq = 0; else if (c->irq) c->irq = 0;
            return;
        }
        { unsigned n = opn, r = opa; c->cycles += 4 + 2 * n;      /* pop (retf = pop sr, pc) */
          while (n--) { ++r; c->r[r] = pop(c, opb); } }
        return;
    }
    r0 = (uint16_t)c->r[opa];
    switch (op1) {
    case 0: c->cycles += 6; r2 = (uint16_t)(c->r[U_BP] + (op & 0x3f)); if (op0 != 0x0d) r1 = rd16(c, r2); break;
    case 1: c->cycles += 2; r1 = op & 0x3f; break;
    case 3: {
        c->cycles += (opa == 7 ? 7 : 6);
        unsigned ls = opn & 3;
        if (opn & 4) {
            switch (ls) {
            case 0: r2 = LREG_I(c, opb); if (op0 != 0x0d) r1 = rd16(c, r2); break;
            case 1: r2 = LREG_I(c, opb); if (op0 != 0x0d) r1 = rd16(c, r2); c->r[opb] = (uint16_t)(c->r[opb] - 1); if (c->r[opb] == 0xffff) SR -= 0x0400; break;
            case 2: r2 = LREG_I(c, opb); if (op0 != 0x0d) r1 = rd16(c, r2); c->r[opb] = (uint16_t)(c->r[opb] + 1); if (c->r[opb] == 0x0000) SR += 0x0400; break;
            case 3: c->r[opb] = (uint16_t)(c->r[opb] + 1); if (c->r[opb] == 0x0000) SR += 0x0400; r2 = LREG_I(c, opb); if (op0 != 0x0d) r1 = rd16(c, r2); break;
            }
        } else {
            switch (ls) {
            case 0: r2 = c->r[opb] & 0xffff; if (op0 != 0x0d) r1 = rd16(c, r2); break;
            case 1: r2 = c->r[opb] & 0xffff; if (op0 != 0x0d) r1 = rd16(c, r2); c->r[opb] = (uint16_t)(c->r[opb] - 1); break;
            case 2: r2 = c->r[opb] & 0xffff; if (op0 != 0x0d) r1 = rd16(c, r2); c->r[opb] = (uint16_t)(c->r[opb] + 1); break;
            case 3: c->r[opb] = (uint16_t)(c->r[opb] + 1); r2 = c->r[opb] & 0xffff; if (op0 != 0x0d) r1 = rd16(c, r2); break;
            }
        }
        break; }
    case 4:
        switch (opn) {
        case 0: c->cycles += (opa == 7 ? 5 : 3); r1 = (uint16_t)c->r[opb]; break;
        case 1: c->cycles += (opa == 7 ? 5 : 4); r0 = (uint16_t)c->r[opb]; r1 = rd16(c, LPC(c)); add_lpc(c, 1); break;
        case 2: c->cycles += (opa == 7 ? 8 : 7); r0 = (uint16_t)c->r[opb]; r2 = rd16(c, LPC(c)); add_lpc(c, 1); if (op0 != 0x0d) r1 = rd16(c, r2); break;
        case 3: c->cycles += (opa == 7 ? 8 : 7); r1 = r0; r0 = (uint16_t)c->r[opb]; r2 = rd16(c, LPC(c)); add_lpc(c, 1); break;
        default: {
            c->cycles += (opa == 7 ? 5 : 3);
            uint32_t sh = (c->r[opb] << 4) | c->sb;
            if (sh & 0x80000) sh |= 0xf00000;
            sh >>= (opn - 3); c->sb = sh & 0x0f; r1 = (uint16_t)(sh >> 4);
            break; }
        }
        break;
    case 5:
        c->cycles += (opa == 7 ? 5 : 3);
        if (opn & 4) { uint32_t sh = ((c->r[opb] << 4) | c->sb) >> (opn - 3); c->sb = sh & 0x0f; r1 = (uint16_t)(sh >> 4); }
        else { uint32_t sh = ((c->sb << 16) | c->r[opb]) << (opn + 1); c->sb = (sh >> 16) & 0x0f; r1 = (uint16_t)sh; }
        break;
    case 6: {
        c->cycles += (opa == 7 ? 5 : 3);
        uint32_t sh = (((c->sb << 16) | c->r[opb]) << 4) | c->sb;
        if (opn & 4) { sh >>= (opn - 3); c->sb = sh & 0x0f; } else { sh <<= (opn + 1); c->sb = (sh >> 20) & 0x0f; }
        r1 = (uint16_t)(sh >> 4);
        break; }
    case 7: c->cycles += (opa == 7 ? 6 : 5); r2 = op & 0x3f; r1 = rd16(c, r2); break;
    default: break;
    }
    int wrt = basic_alu(c, op0, &lres, &r0, &r1, &r2, opa != 7);
    if (wrt) {
        if (op1 == 4 && opn == 3) wr16(c, r2, (uint16_t)lres);
        else c->r[opa] = (uint16_t)lres;
    }
}

static UNSP_HOT UNSP_INL void execute_jumps(UnspCore *c, uint16_t op)
{
    unsigned op0 = (op >> 12) & 15, op1 = (op >> 6) & 7; uint32_t imm = op & 0x3f; int take = 0;
    uint32_t sr = SR;
    switch (op0) {
    case 0: take = !(sr & U_C); break;
    case 1: take = (sr & U_C) != 0; break;
    case 2: take = !(sr & U_S); break;
    case 3: take = (sr & U_S) != 0; break;
    case 4: take = !(sr & U_Z); break;
    case 5: take = (sr & U_Z) != 0; break;
    case 6: take = !(sr & U_N); break;
    case 7: take = (sr & U_N) != 0; break;
    case 8: take = (sr & (U_Z | U_C)) != U_C; break;
    case 9: take = (sr & (U_Z | U_C)) == U_C; break;
    case 10: take = (sr & (U_Z | U_S)) != 0; break;
    case 11: take = !(sr & (U_Z | U_S)); break;
    case 12: take = ((sr & U_N) >> 9) == ((sr & U_S) >> 7); break;
    case 13: take = ((sr & U_N) >> 9) != ((sr & U_S) >> 7); break;
    case 14: take = 1; break;
    default: unknown(c, op); return;
    }
    if (take) { c->cycles += 4; add_lpc(c, (op1 == 0) ? (int32_t)imm : -(int32_t)imm); } else c->cycles += 2;
}

static UNSP_HOT UNSP_INL uint32_t mulx(uint16_t a, int asg, uint16_t b, int bsg)
{
    int64_t x = asg ? (int16_t)a : (int64_t)a, y = bsg ? (int16_t)b : (int64_t)b;
    return (uint32_t)(x * y);
}
static UNSP_HOT UNSP_INL void do_mul(UnspCore *c, uint16_t op)
{
    unsigned opa = (op >> 9) & 7, opb = op & 7; c->cycles += 12;
    uint32_t l = mulx((uint16_t)c->r[opa], (op >> 8) & 1, (uint16_t)c->r[opb], (op >> 12) & 1);
    c->r[U_R4] = l >> 16; c->r[U_R3] = (uint16_t)l;
}
static UNSP_HOT UNSP_INL void do_muls(UnspCore *c, uint16_t op, unsigned size)
{
    unsigned rd = (op >> 9) & 7, rs = op & 7; int sd = (op >> 8) & 1, ss = (op >> 12) & 1;
    uint32_t rdv = c->r[rd] & 0xffff, rsv = c->r[rs] & 0xffff; int64_t lres = 0; uint16_t values[16];
    c->cycles += 10 + 6 * size;
    for (unsigned i = 0; i < size; i++) {
        values[i] = rd16(c, rdv + i); uint16_t rhs = rd16(c, rsv + i);
        lres += (int64_t)(int32_t)mulx(values[i], sd, rhs, ss);
    }
    c->sb = 0;
    if (c->fir_move) for (unsigned i = size - 1; i > 0; i--) wr16(c, rdv + i, values[i - 1]);
    c->r[rd] = (uint16_t)(c->r[rd] + size); c->r[rs] = (uint16_t)(c->r[rs] + size);
    c->r[U_R4] = (uint16_t)(lres >> 16); c->r[U_R3] = (uint16_t)lres;
}

static UNSP_HOT UNSP_INL void divq(UnspCore *c)
{
    if (c->divq_bit == 0xffffffffu) {
        c->divq_bit = 15; c->divq_dividend = (c->r[U_R4] << 16) | c->r[U_R3]; c->divq_divisor = c->r[U_R2]; c->divq_a = 0;
    }
    c->aq = (c->divq_a >> 31) & 1;
    if (c->aq) c->divq_a += c->divq_a + ((c->divq_dividend >> 15) & 1) + c->divq_divisor;
    else c->divq_a += c->divq_a + ((c->divq_dividend >> 15) & 1) - c->divq_divisor;
    c->divq_dividend <<= 1; c->divq_dividend++; c->divq_dividend ^= (c->divq_a >> 31) & 1;
    c->r[U_R3] = (uint16_t)c->divq_dividend; c->divq_bit--;
}

static UNSP_HOT UNSP_INL void bitop_mem_or_reg(UnspCore *c, int mem, uint32_t addr, int regidx, unsigned bitop, unsigned offset)
{
    uint16_t orig = mem ? rd16(c, addr) : (uint16_t)c->r[regidx];
    SR &= ~U_Z; SR |= ((orig >> offset) & 1) ? 0 : U_Z;
    uint16_t nv = orig;
    switch (bitop) { case 1: nv = orig | (1u << offset); break; case 2: nv = orig & ~(1u << offset); break; case 3: nv = orig ^ (1u << offset); break; default: return; }
    if (mem) wr16(c, addr, nv); else c->r[regidx] = nv;
}

static UNSP_HOT UNSP_INL void execute_exxx(UnspCore *c, uint16_t op)
{
    unsigned bitop = (op & 0x0030) >> 4, rd = (op & 0x0e00) >> 9, rs = op & 7, off = op & 15;
    if ((op & 0xf1c8) == 0xe000) { bitop_mem_or_reg(c, 0, 0, rd, bitop, c->r[rs] & 0xf); return; }
    if ((op & 0xf1c0) == 0xe040) { bitop_mem_or_reg(c, 0, 0, rd, bitop, off); return; }
    if ((op & 0xf1c0) == 0xe180) { bitop_mem_or_reg(c, 1, c->r[rd] & 0xffff, 0, bitop, off); return; }
    if ((op & 0xf1c0) == 0xe1c0) { bitop_mem_or_reg(c, 1, (c->r[rd] & 0xffff) | ((uint32_t)get_ds(c) << 16), 0, bitop, off); return; }
    if ((op & 0xf1c8) == 0xe100) { bitop_mem_or_reg(c, 1, c->r[rd] & 0xffff, 0, bitop, c->r[rs] & 0xf); return; }
    if ((op & 0xf1c8) == 0xe140) { bitop_mem_or_reg(c, 1, (c->r[rd] & 0xffff) | ((uint32_t)get_ds(c) << 16), 0, bitop, c->r[rs] & 0xf); return; }
    if ((op & 0xf1f8) == 0xe008) { do_mul(c, op); return; }
    if ((op & 0xf180) == 0xe080) { do_muls(c, op, ((op >> 3) & 15) ? ((op >> 3) & 15) : 16); return; }
    if ((op & 0xf188) == 0xe108) {
        unsigned shift = (op & 0x0070) >> 4; int sh = c->r[rs] & 0x1f;
        switch (shift) {
        case 0: { int16_t v = (int16_t)(uint16_t)c->r[rd]; c->r[rd] = (uint16_t)(v >> sh); return; }
        case 1: { int32_t v = (int32_t)(c->r[rd] << 16); uint32_t res = (uint32_t)(v >> sh); c->r[U_R3] |= (uint16_t)res; c->r[U_R4] = (uint16_t)(res >> 16); return; }
        case 2: { uint32_t v = (uint16_t)c->r[rd]; c->r[rd] = (uint16_t)(v << sh); return; }
        case 3: { uint32_t v = (uint16_t)c->r[rd]; uint32_t res = v << sh; c->r[U_R3] = (uint16_t)res; c->r[U_R4] |= (uint16_t)(res >> 16); return; }
        case 4: { uint32_t v = (uint16_t)c->r[rd]; c->r[rd] = (uint16_t)(v >> sh); return; }
        case 5: { uint32_t v = c->r[rd] << 16; uint32_t res = v >> sh; c->r[U_R3] |= (uint16_t)res; c->r[U_R4] = (uint16_t)(res >> 16); return; }
        default: unknown(c, op); return;
        }
    }
    unknown(c, op);
}

/* ---- extended group (ISA 2.0), prefix 0xff80 ---- */
static UNSP_HOT UNSP_INL void execute_extended(UnspCore *c, uint16_t op)
{
    uint16_t ximm = rd16(c, LPC(c)); add_lpc(c, 1);
    unsigned sel = (ximm & 0x01f0) >> 4;
    unsigned aluop = (ximm & 0xf000) >> 12;
    unsigned rb = ximm & 0x000f, ra = ((ximm & 0x0e00) >> 9) | ((ximm & 0x0100) >> 5);
    uint32_t lres = 0, st = 0;
    switch (sel) {
    case 0x00: case 0x10: {
        uint16_t b = (uint16_t)c->r[ra], cc = (uint16_t)c->r[rb]; st = b;
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, ra != 7)) c->r[ra] = (uint16_t)lres;
        return; }
    case 0x02: {
        unsigned size = (ximm & 0x7000) >> 12, rx = (ximm & 0x0e00) >> 9; if (size == 0) size = 8;
        if (ximm & 0x8000) { while (size--) { push(c, c->r[((rx--) & 7) + 8], rb); } }
        else { while (size--) { c->r[((++rx) & 7) + 8] = pop(c, rb); } }
        return; }
    case 0x04: case 0x14: {
        uint16_t imm2 = rd16(c, LPC(c)); add_lpc(c, 1);
        uint16_t b = (uint16_t)c->r[rb]; st = 0;
        if (aluop == 0xd) { unknown(c, op); return; }
        if (basic_alu(c, aluop, &lres, &b, &imm2, &st, ra != 7)) c->r[ra] = (uint16_t)lres;
        return; }
    case 0x06: case 0x16: {
        uint16_t imm2 = rd16(c, LPC(c)); add_lpc(c, 1);
        uint16_t b = (uint16_t)c->r[rb], cc = rd16(c, imm2); st = imm2;
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, ra != 7)) c->r[ra] = (uint16_t)lres;
        return; }
    case 0x07: case 0x17: {
        uint16_t imm2 = rd16(c, LPC(c)); add_lpc(c, 1);
        uint16_t b = (uint16_t)c->r[ra], cc = (uint16_t)c->r[rb]; st = imm2;
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, 1)) wr16(c, imm2, (uint16_t)lres);
        return; }
    case 0x08: case 0x09: case 0x0a: case 0x0b: {
        uint16_t r0, r1 = 0; uint32_t r2 = 0;
        unsigned ry = (ximm & 7) + 8, rx = ((ximm & 0x0e00) >> 9) + 8, use_ds = (ximm >> 5) & 1, form = (ximm & 0x0018) >> 3;
        r0 = (uint16_t)c->r[rx];
        switch (form) {
        case 0: r2 = use_ds ? LREG_I(c, ry) : (c->r[ry] & 0xffff); if (aluop != 0xd) r1 = rd16(c, r2); break;
        case 1: r2 = use_ds ? LREG_I(c, ry) : (c->r[ry] & 0xffff); if (aluop != 0xd) r1 = rd16(c, r2); c->r[ry] = (uint16_t)(c->r[ry] - 1); if (c->r[ry] == 0xffff && use_ds) SR -= 0x0400; break;
        case 2: r2 = use_ds ? LREG_I(c, ry) : (c->r[ry] & 0xffff); if (aluop != 0xd) r1 = rd16(c, r2); c->r[ry] = (uint16_t)(c->r[ry] + 1); if (c->r[ry] == 0 && use_ds) SR += 0x0400; break;
        case 3: c->r[ry] = (uint16_t)(c->r[ry] + 1); if (c->r[ry] == 0 && use_ds) SR += 0x0400; r2 = use_ds ? LREG_I(c, ry) : (c->r[ry] & 0xffff); if (aluop != 0xd) r1 = rd16(c, r2); break;
        }
        if (basic_alu(c, aluop, &lres, &r0, &r1, &r2, aluop != 7)) c->r[rx] = (uint16_t)lres;
        return; }
    case 0x18: case 0x19: case 0x1a: case 0x1b: {
        unsigned rx = ((ximm & 0x0e00) >> 9) + 8; uint16_t b = (uint16_t)c->r[rx], cc = ximm & 0x3f; st = 0;
        if (aluop == 0xd) { unknown(c, op); return; }
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, 1)) c->r[rx] = (uint16_t)lres;
        return; }
    case 0x0c: case 0x0d: case 0x0e: case 0x0f: {
        unsigned rx = ((ximm & 0x0e00) >> 9) + 8; uint32_t addr = (uint16_t)(c->r[U_BP] + (ximm & 0x3f));
        uint16_t b = (uint16_t)c->r[rx], cc = rd16(c, addr); st = addr;
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, 1)) c->r[rx] = (uint16_t)lres;
        return; }
    case 0x1c: case 0x1d: case 0x1e: case 0x1f: {
        unsigned rx = ((ximm & 0x0e00) >> 9) + 8; uint32_t a6 = ximm & 0x3f;
        uint16_t b = (uint16_t)c->r[rx], cc = rd16(c, a6); st = a6;
        if (basic_alu(c, aluop, &lres, &b, &cc, &st, 1)) c->r[rx] = (uint16_t)lres;
        return; }
    }
    unknown(c, op);
}

static UNSP_HOT UNSP_INL void execute_fxxx(UnspCore *c, uint16_t op)
{
    unsigned g = (op & 0x01c0) >> 6;
    c->cycles += 1;
    switch (g) {
    case 0:
        if ((op & 0xffc0) == 0xfe00) { set_ds(c, op & 0x3f); return; }
        if ((op & 0xf1f8) == 0xf020) { c->r[op & 7] = get_ds(c); return; }
        if ((op & 0xf1f8) == 0xf028) { set_ds(c, (uint16_t)c->r[op & 7]); return; }
        if ((op & 0xf1f8) == 0xf030) { c->r[op & 7] = get_fr(c); return; }
        if ((op & 0xf1f8) == 0xf038) { set_fr(c, (uint16_t)c->r[op & 7]); return; }
        do_mul(c, op); return;
    case 1:
        if ((op & 0xf3c0) == 0xf040) {                                /* call a22 */
            c->cycles += 9;
            uint16_t r1 = rd16(c, LPC(c)); add_lpc(c, 1);
            push(c, PCR, U_SP); push(c, SR, U_SP);
            PCR = r1; SR = (SR & 0xffc0) | (op & 0x3f);
            return;
        }
        if ((op & 0xf3c0) == 0xf240) {                                /* bitop [a16] / ds:[a16] */
            unsigned bitop = (op & 0x0030) >> 4, off = op & 15, d = (op & 0x0400) >> 10;
            uint16_t imm16 = rd16(c, LPC(c)); add_lpc(c, 1);
            bitop_mem_or_reg(c, 1, d ? (imm16 | ((uint32_t)get_ds(c) << 16)) : imm16, 0, bitop, off);
            return;
        }
        unknown(c, op); return;
    case 2:
        if ((op & 0xffc0) == 0xfe80) {                                /* goto a22 */
            c->cycles += 5; PCR = rd16(c, LPC(c)); SR = (SR & 0xffc0) | (op & 0x3f); return;
        }
        do_muls(c, op, ((op >> 3) & 7) ? ((op >> 3) & 7) : 16); return;
    case 3:
        if ((op & 0xffc0) == 0xfec0) {                                /* goto mr */
            c->cycles += 5; PCR = (uint16_t)c->r[U_R3]; SR = (SR & 0xffc0) | (c->r[U_R4] & 0x3f); return;
        }
        do_muls(c, op, ((op >> 3) & 7) + 8); return;
    case 4:
        if ((op & 0xf1f8) == 0xf108) { do_mul(c, op); return; }
        unknown(c, op); return;
    case 5: {
        switch (op) {
        case 0xf146: case 0xf346: case 0xf546: case 0xf746: case 0xf946: case 0xfb46: case 0xfd46: case 0xff46: c->fra = 0; return;
        case 0xf147: case 0xf347: case 0xf547: case 0xf747: case 0xf947: case 0xfb47: case 0xfd47: case 0xff47: c->fra = 1; return;
        case 0xf14a: case 0xf34a: case 0xf54a: case 0xf74a: case 0xf94a: case 0xfb4a: case 0xfd4a: case 0xff4a: if (c->bnk) swap_bank(c); c->bnk = 0; return;
        case 0xf14b: case 0xf34b: case 0xf54b: case 0xf74b: case 0xf94b: case 0xfb4b: case 0xfd4b: case 0xff4b: if (!c->bnk) swap_bank(c); c->bnk = 1; return;
        case 0xf14d: case 0xf34d: case 0xf54d: case 0xf74d: case 0xf94d: case 0xfb4d: case 0xfd4d: case 0xff4d: c->ine = 0; return;
        case 0xf14f: case 0xf34f: case 0xf54f: case 0xf74f: case 0xf94f: case 0xfb4f: case 0xfd4f: case 0xff4f: c->ine = 1; return;
        case 0xf144: case 0xf344: case 0xf544: case 0xf744: case 0xf944: case 0xfb44: case 0xfd44: case 0xff44: c->fir_move = 1; return;
        case 0xf145: case 0xf345: case 0xf545: case 0xf745: case 0xf945: case 0xfb45: case 0xfd45: case 0xff45: c->fir_move = 0; return;
        case 0xf140: case 0xf340: case 0xf540: case 0xf740: case 0xf940: case 0xfb40: case 0xfd40: case 0xff40: c->enable_irq = 0; c->enable_fiq = 0; return;
        case 0xf141: case 0xf341: case 0xf541: case 0xf741: case 0xf941: case 0xfb41: case 0xfd41: case 0xff41: c->enable_irq = 1; c->enable_fiq = 0; return;
        case 0xf142: case 0xf342: case 0xf542: case 0xf742: case 0xf942: case 0xfb42: case 0xfd42: case 0xff42: c->enable_irq = 0; c->enable_fiq = 1; return;
        case 0xf143: case 0xf343: case 0xf543: case 0xf743: case 0xf943: case 0xfb43: case 0xfd43: case 0xff43: c->enable_irq = 1; c->enable_fiq = 1; return;
        case 0xf148: case 0xf348: case 0xf548: case 0xf748: case 0xf948: case 0xfb48: case 0xfd48: case 0xff48: c->enable_irq = 0; return;
        case 0xf149: case 0xf349: case 0xf549: case 0xf749: case 0xf949: case 0xfb49: case 0xfd49: case 0xff49: c->enable_irq = 1; return;
        case 0xf14c: case 0xf34c: case 0xf54c: case 0xf74c: case 0xf94c: case 0xfb4c: case 0xfd4c: case 0xff4c: c->enable_fiq = 0; return;
        case 0xf14e: case 0xf34e: case 0xf54e: case 0xf74e: case 0xf94e: case 0xfb4e: case 0xfd4e: case 0xff4e: c->enable_fiq = 1; return;
        default: break;
        }
        if ((op & 0xf1f7) == 0xf161 || (op & 0xf1f7) == 0xf161) {}
        unsigned low = op & 0x7f;
        if ((low & 0x70) == 0x60 || (low & 0x70) == 0x70) {
            switch (low & 7) {
            case 1: { uint32_t addr = (c->r[U_R3] & 0xffff) | ((c->r[U_R4] & 0x3f) << 16);       /* call mr */
                      push(c, PCR, U_SP); push(c, SR, U_SP); PCR = addr & 0xffff; SR = (SR & 0xffc0) | ((addr >> 16) & 0x3f); return; }
            case 3: divq(c); return;
            case 4: { uint16_t r4 = (uint16_t)c->r[U_R4]; int n = 0; if (r4 & 0x8000) { while (n < 16 && (r4 & (0x8000 >> n))) n++; } else { while (n < 16 && !(r4 & (0x8000 >> n))) n++; } c->r[U_R2] = n - 1; return; }
            case 5: return;                                                                      /* nop */
            default: break;
            }
        }
        unknown(c, op); return; }
    case 6:
        if (op == 0xff80) { execute_extended(c, op); return; }
        do_muls(c, op, ((op >> 3) & 7) ? ((op >> 3) & 7) : 16); return;
    default:
        do_muls(c, op, ((op >> 3) & 7) + 8); return;
    }
}

/* host helper: do what a RETF would (pop SR, PC): used when the host replaces a whole firmware function */
void unsp_host_retf(UnspCore *c) { uint16_t sr = pop(c, U_SP); uint16_t pc = pop(c, U_SP); SR = sr; PCR = pc; }

#ifdef UNSP_COV
uint32_t unsp_cov[1 << 22];
#endif
#ifdef UNSP_TR
/* ---- ahead-of-time translated firmware code (tools/smart/tr_gen.py writes smart_tr_*.c from the owner's dump; smart_trt.h: what the two sides agree on). Whole functions of the game
 * run as C; whatever is not translated goes back to the interpreter, which carries on from there and comes back at the next entry. ---- */
#ifdef UNSP_TRVERIFY
#include <stdio.h>
#include <stdlib.h>
/* the log: three words an access, the address (bit 31: a write), the value and which of its bits matter */
static int tr_logging; static uint32_t *tr_log; static uint32_t tr_nlog, tr_logcap = 3 << 19; static int tr_log_over; uint32_t tr_live;
static void tr_note(uint32_t tagged, uint32_t v, uint32_t mask)
{
    if (!tr_logging || (tagged & 0x7fffffffu) >= 0x9000) return;
    if (tr_nlog + 3 > tr_logcap) { tr_log_over = 1; return; }
    tr_log[tr_nlog++] = tagged; tr_log[tr_nlog++] = v & 0xffff; tr_log[tr_nlog++] = mask;
}
uint32_t tr_rd_log(UnspCore *c, uint32_t a) { a &= 0x3fffffu; uint16_t v = UNSP_RD(c, a); tr_note(a, v, 0xffff); return v; }
void tr_wr_log(UnspCore *c, uint32_t a, uint32_t v, uint32_t mask) { a &= 0x3fffffu; tr_note(a | 0x80000000u, v, mask); UNSP_WR(c, a, (uint16_t)v); }
void fv_log(uint32_t tagged, uint16_t v) { tr_note(tagged, v, 0xffff); }
#endif
#include "smart_trt.h"
#include "smart_tr_gen.h"
uint64_t unsp_tr_calls, unsp_tr_verified, unsp_tr_bad, unsp_tr_skipped;
uint32_t unsp_prof_tr, unsp_prof_int, unsp_prof_nint;
static int tr_on;
int unsp_tr_init(UnspCore *c, int enable)
{
    tr_on = 0; if (!enable) return 0;
    for (int i = 0; i < TR_NCHK; i++) if (rd16(c, tr_chk_addr[i]) != tr_chk_val[i]) return 0;       /* a different ROM: the translation does not apply */
#ifdef UNSP_TRVERIFY
    if (!tr_log) tr_log = (uint32_t *)malloc(tr_logcap * 4);
#endif
    tr_on = 1; return TR_NENTRIES;
}
static inline UNSP_HOT int tr_find_idx(uint32_t lpc, uint32_t *fi, uint32_t *ei)
{
    if (lpc - 0x9000u >= TR_MAXADDR - 0x9000u) return 0;
    uint32_t h = (lpc * 2654435761u) >> (32 - TR_HBITS);
    for (;;) {
        uint32_t k = tr_hkey[h];
        if (k == lpc) { uint32_t v = tr_hval[h]; *fi = v >> 16; *ei = v & 0xffff; return 1; }
        if (k == 0xffffffffu) return 0;
        h = (h + 1) & (TR_HSZ - 1);
    }
}
#ifndef TR_SP_FROM
#define TR_SP_FROM 0x0400u                    /* the game's stack lies in the main RAM: translated code reaches it without looking. Outside these bounds the interpreter does the work */
#define TR_SP_TO (0x2800u - 4u)
#endif
#ifdef UNSP_TRVERIFY
static uint32_t tr_run_verified(UnspCore *c, unsigned fi, unsigned ei, uint16_t *sp, int left);
#endif
#ifdef TR_STATS
#include "tr_stats.h"                         /* counters for the bench: tools/smart/bench */
#else
#define TR_GOES_IN(c, sp) ((void)0)
#define TR_CAME_OUT(c) ((void)0)
#define TR_REFUSED(c) ((void)0)
#define TR_HOST_CALL(fn) ((void)0)
#define TR_TOUCHED(way, a) ((void)0)
#endif
/* run translated code from here. 0: it did not take it, the interpreter has to do this instruction */
static UNSP_HOT int tr_enter(UnspCore *c, unsigned fi, unsigned ei)
{
    const uint32_t sp = c->r[U_SP] & 0xffff;
    if (sp - TR_SP_FROM >= TR_SP_TO - TR_SP_FROM) { TR_REFUSED(c); return 0; }
    TR_GOES_IN(c, sp);
    const uint64_t room = c->limit > c->cycles ? c->limit - c->cycles : 0; const int left = room > 0x3fffffffu ? 0x3fffffff : (int)room;
    c->tr_end = c->cycles + (uint32_t)left; c->left = left;
#ifdef UNSP_TRVERIFY
    const uint32_t back = tr_run_verified(c, fi, ei, TR_BASE + sp, left);
#else
    const uint32_t back = tr_fns[fi](c, ei, TR_BASE + sp, left);
#endif
    if (!back && c->left == left) { TR_REFUSED(c); return 0; }
    c->cycles = c->tr_end - (int64_t)c->left;
    if (back) c->r[U_PC] = back & 0xffff;                    /* (a return: sr, with the page of the address, and sp are set) */
    TR_CAME_OUT(c);
    return 1;
}
/* what the translated code calls */
UNSP_HOT uint16_t *tr_mid(UnspCore *c, const TrEntry *e, uint16_t *sp)
{
    if (e->bp != TR_NOBP && (c->r[U_BP] & 0xffff) != (uint32_t)(sp + e->bp - TR_BASE)) return 0;      /* bp is not where it stands at this place: not for us */
    return sp - e->so;
}
UNSP_HOT uint32_t tr_exit(UnspCore *c, const TrExit *x, uint16_t *b, int left, uint32_t ds, uint32_t flags)
{
    c->r[U_PC] = x->pc; c->r[U_SP] = (uint32_t)(b + x->so - TR_BASE); c->r[U_SR] = (ds & 0x3f) << 10 | (x->flags ? flags : 0) | x->cs; c->left = left - x->pend;
    return 0;
}
UNSP_HOT uint32_t tr_host(UnspCore *c, uint32_t fn, uint16_t *sp, int left)
{
    c->r[U_SP] = (uint32_t)(sp - TR_BASE); c->r[U_PC] = fn & 0xffff; c->r[U_SR] = (c->r[U_SR] & 0xffc0) | fn >> 16; c->left = left;
#ifndef UNSP_TRVERIFY                                     /* (the self test has to see the game's own function) */
    TR_HOST_CALL(fn);
    if (c->hook) { c->cycles = c->tr_end - (int64_t)left; if (c->hook(c, fn)) { c->left = (int32_t)(c->tr_end - c->cycles); return LPC(c); } }
#endif
    return 0;
}
UNSP_HOT uint32_t tr_rd(uint32_t a) { a &= 0x3fffffu; TR_TOUCHED(0, a); return UNSP_RD(&LC, a); }
UNSP_HOT void tr_wr(uint32_t a, uint32_t v) { a &= 0x3fffffu; TR_TOUCHED(1, a); UNSP_WR(&LC, a, (uint16_t)v); }
UNSP_HOT uint32_t tr_rd_timed(UnspCore *c, uint32_t a, int left) { c->cycles = c->tr_end - (int64_t)left; return UNSP_RD(c, a); }
UNSP_HOT void tr_divq(UnspCore *c) { t_divq(c, (TrRegs *)c->r); }
UNSP_HOT uint32_t tr_get_fr(UnspCore *c) { return t_get_fr(c); }
UNSP_HOT void tr_set_fr(UnspCore *c, uint32_t v) { t_set_fr(c, (TrRegs *)c->r, (uint16_t)v); }      /* (never a change of the register bank) */
UNSP_HOT uint32_t tr_goto(UnspCore *c, uint32_t to, uint16_t *sp, int left, uint32_t sr)
{
    c->r[U_PC] = to & 0xffff; c->r[U_SP] = (uint32_t)(sp - TR_BASE); c->r[U_SR] = (sr & 0xffc0) | to >> 16; c->left = left;
    return 0;
}
UNSP_HOT uint32_t tr_reti(UnspCore *c, uint16_t *sp, int left)
{
    c->r[U_SP] = (uint32_t)(sp - TR_BASE);
    if (c->ine) t_set_fr(c, (TrRegs *)c->r, t_pop(c, (TrRegs *)c->r, U_SP));
    { const uint32_t sr = t_pop(c, (TrRegs *)c->r, U_SP), pc = t_pop(c, (TrRegs *)c->r, U_SP); c->r[U_SR] = sr; c->r[U_PC] = pc; }
    if (c->fiq) c->fiq = 0; else if (c->irq) c->irq = 0;
    c->left = left;
    return 0;
}
#endif
uint64_t unsp_n_interp;
UNSP_IRAM uint64_t unsp_run_lim(UnspCore *c, uint32_t count, uint64_t limit);
#ifdef UNSP_TRVERIFY
/* self test: run the translated function for real while logging its memory traffic, then rewind the CPU and run the interpreter over the same instructions with the memory answers
 * replayed from the log (writes are compared, not repeated); every register and the cycle count must come out identical */
static uint32_t tr_rp; static int tr_rp_bad; static uint16_t (*tr_real_rd)(UnspCore *, uint32_t); static void (*tr_real_wr)(UnspCore *, uint32_t, uint16_t); static uint32_t tr_rp_a, tr_rp_i;
static uint16_t tr_replay_rd(UnspCore *c, uint32_t a)
{
    a &= 0x3fffff; if (a >= 0x9000) return tr_real_rd(c, a);
    if (tr_rp + 3 > tr_nlog || tr_log[tr_rp] != a) { if (!tr_rp_bad) { tr_rp_bad = 1; tr_rp_a = a; tr_rp_i = tr_rp; } return 0; }
    uint16_t v = (uint16_t)tr_log[tr_rp + 1]; tr_rp += 3; return v;
}
static void tr_replay_wr(UnspCore *c, uint32_t a, uint16_t v)
{
    a &= 0x3fffff; if (a >= 0x9000) { tr_real_wr(c, a, v); return; }
    if (tr_rp + 3 > tr_nlog || tr_log[tr_rp] != (a | 0x80000000u) || ((tr_log[tr_rp + 1] ^ v) & tr_log[tr_rp + 2])) { if (!tr_rp_bad) { tr_rp_bad = 2; tr_rp_a = a; tr_rp_i = tr_rp; } return; }
    tr_rp += 3;
}
static void tr_report(UnspCore *s0, UnspCore *e, const char *what, uint32_t a, uint32_t b)
{
    unsp_tr_bad++;
    if (unsp_tr_bad <= 12) fprintf(stderr, "TR MISMATCH at entry %06x (%s %x vs %x) instr %llu\n", unsp_lpc(s0), what, a, b, (unsigned long long)(e->instr - s0->instr));
    if (unsp_tr_bad <= 4 && getenv("TRV")) {
        fprintf(stderr, "  before %05x %05x %05x %05x %05x %05x sr %04x pc %04x\n  after  %05x %05x %05x %05x %05x %05x sr %04x pc %04x  live %x\n  log:", s0->r[0], s0->r[1], s0->r[2], s0->r[3], s0->r[4], s0->r[5], s0->r[6], s0->r[7], e->r[0], e->r[1], e->r[2], e->r[3], e->r[4], e->r[5], e->r[6], e->r[7], tr_live);
        for (uint32_t i = 0; i < tr_nlog && i < 3 * 60; i += 3) fprintf(stderr, " %s%04x=%04x", tr_log[i] >> 31 ? "W" : "", tr_log[i] & 0xffff, tr_log[i + 1]);
        fprintf(stderr, "\n");
    }
}
#ifdef UNSP_FAST
static int fast_on;
#endif
static uint32_t tr_run_verified(UnspCore *c, unsigned fi, unsigned ei, uint16_t *sp, int left)
{
    static UnspCore s0, e, r;
    s0 = *c; tr_nlog = 0; tr_log_over = 0; tr_logging = 1; tr_live = 1023;
    const uint32_t back = tr_fns[fi](c, ei, sp, left);
    tr_logging = 0; e = *c;
    if (!back && c->left == left) { if (e.instr != s0.instr || tr_nlog || memcmp(e.r, s0.r, sizeof e.r)) tr_report(&s0, &e, "did something and gave up", 0, 0); return 0; }
    if (tr_log_over) { unsp_tr_skipped++; return back; }
    e.cycles = e.tr_end - (int64_t)e.left; if (back) e.r[U_PC] = back & 0xffff;
    const uint64_t ni = e.instr - s0.instr; const uint32_t live = tr_live;
    *c = s0; tr_real_rd = c->rd; tr_real_wr = c->wr; c->rd = tr_replay_rd; c->wr = tr_replay_wr; c->hook = 0; c->sirq = 0; tr_rp = 0; tr_rp_bad = 0; tr_on = 0;
#ifdef UNSP_FAST
    const int fast_was = fast_on; fast_on = 0;
#endif
    { const uint64_t lim = c->limit; unsp_run_lim(c, (uint32_t)ni, ~0ull); c->limit = lim; }
#ifdef UNSP_FAST
    fast_on = fast_was;
#endif
    tr_on = 1; r = *c; *c = e; c->cycles = s0.cycles;
    unsp_tr_verified++;
    if (tr_rp_bad) { tr_report(&s0, &e, tr_rp_bad == 1 ? "read addr" : "write", tr_rp_a, tr_rp_i / 3); return back; }
    if (tr_rp != tr_nlog) { tr_report(&s0, &e, "memory events left", tr_rp / 3, tr_nlog / 3); return back; }
    for (int i = 0; i < 8; i++) {
        if (i == U_SR) { const uint32_t m = 0x3f | (live & 1 ? U_N : 0) | (live & 2 ? U_Z : 0) | (live & 4 ? U_S : 0) | (live & 8 ? U_C : 0) | (live & 256 ? 0xfc00 : 0); if ((r.r[i] ^ e.r[i]) & m) { tr_report(&s0, &e, "sr", r.r[i] & 0xffff, e.r[i] & 0xffff); return back; } continue; }
        if (i >= 1 && i <= 4 && !(live >> (i + 3) & 1)) continue;
        if ((r.r[i] ^ e.r[i]) & 0xffff) { tr_report(&s0, &e, "reg", i, ((r.r[i] & 0xffff) << 16) | (e.r[i] & 0xffff)); return back; }
        if (e.r[i] >> 16) { tr_report(&s0, &e, "a register with more than 16 bits", i, e.r[i]); return back; }
    }
    const int64_t off = (int64_t)(r.cycles - e.cycles); if (off > (int64_t)ni || -off > (int64_t)ni) { tr_report(&s0, &e, "cycles", (uint32_t)(r.cycles - s0.cycles), (uint32_t)(e.cycles - s0.cycles)); return back; }
    if (((live & 512) && r.sb != e.sb) || r.aq != e.aq || r.fra != e.fra || r.bnk != e.bnk || r.ine != e.ine || r.pri != e.pri || r.fir_move != e.fir_move || r.enable_irq != e.enable_irq || r.enable_fiq != e.enable_fiq || r.irq != e.irq || r.fiq != e.fiq || memcmp(r.secbank, e.secbank, sizeof r.secbank) || r.divq_bit != e.divq_bit || r.divq_a != e.divq_a || r.unknown_n != e.unknown_n || r.divq_dividend != e.divq_dividend) { tr_report(&s0, &e, "state", 0, 0); return back; }
    return back;
}
#endif
/* the "remaining" group (ALU ops, push, pop) through the specialised handlers of unsp_tr.h (same code the translated functions use): decode once, fold by (op0, op1) */
static UNSP_HOT inline uint32_t fast_rem_cost(uint16_t op)
{
    unsigned op0 = (op >> 12) & 15, op1 = (op >> 6) & 7, opn = (op >> 3) & 7; unsigned lower = (op1 << 4) | op0;
    if (lower == 0x2d || lower == 0x29) return 4 + 2 * opn;
    switch (op1) { case 0: return 6; case 1: return 2; case 3: return 6; case 4: return opn == 0 ? 3 : (opn == 1 ? 4 : (opn <= 3 ? 7 : 3)); case 5: case 6: return 3; case 7: return 5; default: return 0; }
}
static UNSP_HOT inline int fast_rem_ok(uint16_t op)
{
    unsigned opa = (op >> 9) & 7, op1 = (op >> 6) & 7, opb = op & 7;
    if (op == 0x9a98 || opa == 7) return 0;                       /* reti, writes to the pc: the original handler */
    if (op1 >= 3 && op1 <= 6 && opb == 7) return 0;               /* the pc as an operand */
    unsigned lower = (op1 << 4) | (op >> 12);
    if (lower == 0x29) { unsigned opn = (op >> 3) & 7; if (opa + opn >= 6) return 0; }     /* pops that reach sr / pc */
    return 1;
}
static UNSP_HOT inline void fast_rem(UnspCore *c, uint16_t op)
{
    TrRegs *t = (TrRegs *)c->r; unsigned op1 = (op >> 6) & 7, opn = (op >> 3) & 7; uint16_t e0 = 0;
    if (op1 == 4 && opn >= 1 && opn <= 3) { e0 = rd16(c, LPC(c)); add_lpc(c, 1); }
    c->cycles += fast_rem_cost(op);
    t_rem(c, t, op, e0, 15);
}
#ifdef UNSP_FAST
#include "unsp_fast.h"
#endif
#ifdef UNSP_FASTVERIFY
/* self test of the fast loop: run it for real (logging the memory traffic), rewind, replay the plain interpreter over the same number of instructions with the memory answers taken
 * from the log, compare everything. Interrupts are held off for both; run with NOIDLE=1 NOTR=1 (the host's function replacements change state behind the log's back). */
static UNSP_HOT uint64_t fast_run_verified(UnspCore *c, uint32_t count, uint64_t limit)
{
    static UnspCore s0, e, r; uint32_t sirq = c->sirq;
    if (c->sirq && (c->enable_irq | c->enable_fiq)) check_irqs(c);                      /* interrupts are taken here (before the verified stretch) */
    s0 = *c; s0.sirq = 0; tr_nlog = 0; tr_log_over = 0; tr_logging = 1; fast_hook_hit = 0; fast_verifying = 1;
    uint64_t k = unsp_run_fast(c, count, limit);
    fast_verifying = 0; tr_logging = 0; e = *c; (void)sirq;
    if (tr_log_over || !k || fast_hook_hit) return k;
    *c = s0; tr_real_rd = c->rd; tr_real_wr = c->wr; c->rd = tr_replay_rd; c->wr = tr_replay_wr; c->hook = 0; tr_rp = 0; tr_rp_bad = 0; fast_on = 0;
    unsp_run_lim(c, (uint32_t)k, ~0ull);
    fast_on = 1; r = *c; r.sirq = e.sirq; *c = e;
    unsp_tr_verified++;
    if (tr_rp_bad) { tr_report(&s0, &e, tr_rp_bad == 1 ? "fast: read addr" : "fast: write", tr_rp_a, tr_rp_i); return k; }
    if (tr_rp != tr_nlog) { tr_report(&s0, &e, "fast: memory events left", tr_rp, tr_nlog); return k; }
    for (int i = 0; i < 16; i++) if (i != U_PC && r.r[i] != e.r[i]) { tr_report(&s0, &e, "fast: reg", i, ((r.r[i] & 0xffff) << 16) | (e.r[i] & 0xffff)); return k; }
    if (r.r[U_PC] != e.r[U_PC]) { tr_report(&s0, &e, "fast: pc", r.r[U_PC], e.r[U_PC]); return k; }
    if (r.cycles != e.cycles) { tr_report(&s0, &e, "fast: cycles", (uint32_t)r.cycles, (uint32_t)e.cycles); return k; }
    if (r.sb != e.sb || r.aq != e.aq || r.fra != e.fra || r.bnk != e.bnk || r.ine != e.ine || r.pri != e.pri || r.fir_move != e.fir_move || r.enable_irq != e.enable_irq || r.enable_fiq != e.enable_fiq || r.irq != e.irq || r.fiq != e.fiq || memcmp(r.secbank, e.secbank, sizeof r.secbank) || r.divq_bit != e.divq_bit || r.divq_a != e.divq_a || r.unknown_n != e.unknown_n) { tr_report(&s0, &e, "fast: state", 0, 0); return k; }
    return k;
}
#endif
UNSP_IRAM uint64_t unsp_run_lim(UnspCore *c, uint32_t count, uint64_t limit)
{
    uint32_t n = 0; c->stop = 0; c->limit = limit;
    while (n < count && c->cycles < limit && !c->stop) {
#ifdef UNSP_FAST
        if (fast_on) {
#ifdef UNSP_FASTVERIFY
            uint64_t k = fast_run_verified(c, count - n, limit);
#else
            uint64_t k = unsp_run_fast(c, count - n, limit);
#endif
            if (k) { if (c->stop) break; continue; }
        }
#endif
        uint32_t lpc = LPC(c);
        if (__builtin_expect(c->hookmask[lpc & 0xff] != 0, 0) && c->hookhi[((lpc >> 8) ^ (lpc >> 16)) & 0xff] && c->hook && c->hook(c, lpc)) { n++; if (c->stop) break; continue; }
#ifdef UNSP_TR
        if (tr_on) {
            uint32_t fi, ei;
            if (tr_find_idx(lpc, &fi, &ei)) {
                unsp_tr_calls++;
                if (tr_enter(c, fi, ei)) { if (c->sirq) check_irqs(c); continue; }      /* progress: go round (interrupts, the cycle limit, the next hook) */
            }
        }
#endif
#ifdef UNSP_PROF
        uint32_t pi0 = SM_NOW();
#endif
        uint16_t op = rd16(c, lpc);
#ifdef UNSP_COV
        unsp_cov[lpc & 0x3fffff]++;
#endif
        add_lpc(c, 1);
        unsigned op0 = op >> 12, opa = (op >> 9) & 7, op1 = (op >> 6) & 7;
        if (op0 == 0xf) execute_fxxx(c, op);
        else if (op0 < 0xf && opa == 7 && op1 < 2) execute_jumps(c, op);
        else if (op0 == 0xe) execute_exxx(c, op);
#ifndef UNSP_NOFAST
        else if (fast_rem_ok(op)) fast_rem(c, op);
#endif
        else execute_remaining(c, op);
#ifdef UNSP_PROF
        unsp_prof_int += SM_NOW() - pi0; unsp_prof_nint++;
#endif
        n++;
        if (c->sirq && (c->enable_irq | c->enable_fiq) && op != 0x9a98) check_irqs(c);        /* a pending line does nothing while both interrupt enables are off */
        if (c->stop) break;
    }
    c->instr += n; unsp_n_interp += n;
    return n;
}
UNSP_IRAM uint64_t unsp_run(UnspCore *c, uint32_t count) { return unsp_run_lim(c, count, ~0ull); }
#ifndef UNSP_FAST
int unsp_fast_init(UnspCore *c, int enable) { (void)c; (void)enable; return 0; }
#endif
#ifndef UNSP_TR
uint32_t unsp_prof_tr, unsp_prof_int, unsp_prof_nint;
int unsp_tr_init(UnspCore *c, int enable) { (void)c; (void)enable; return 0; }
uint64_t unsp_tr_calls, unsp_tr_verified, unsp_tr_bad, unsp_tr_skipped;
#endif
