/* Tamagotchi Uratama emulation core: see ura_core.h. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2", "jump-tables", "tree-switch-conversion")   /* the firmware is built with -Os -fno-jump-tables: the opcode switch needs its table */
#endif
#include "ura_core.h"
#include "ura_tables.h"
#include <string.h>

#define INL static inline __attribute__((always_inline))

/* registers */
#define R_BANK     0x00
#define R_INT      0x01   /* read: pending, write: enable mask (and clears pending) */
#define R_INT_CLR  0x02
#define R_CPU      0x04   /* 7 = halt */
#define R_PA_ATTR  0x06
#define R_PA_DIR   0x07
#define R_PA       0x08
#define R_PB       0x0A
#define R_PC       0x0B
#define R_TBASE    0x0C   /* write: time base rates, read: the 1024 Hz counter */
#define R_TCTL     0x0F   /* timer 0 source bits 5-6 (0x20 = CPU clock), timer 1 source bits 0-1 (2 = 32768 Hz) */
#define R_TM0L     0x10
#define R_TM0H     0x11
#define R_AUD0     0x12
#define R_TM1L     0x14
#define R_TM1H     0x15
#define R_WAKE     0x18
#define R_PB_ATTR  0x28
#define R_PB_DIR   0x29
#define R_PC_ATTR  0x2A
#define R_PC_DIR   0x2B

/* interrupt flags (register 01) and wake-up flags (register 18) */
#define I_TBL   0x04   /* time base low: 2 / 4 / 8 / 16 Hz */
#define I_TBH   0x08   /* time base high: 128 .. 1024 Hz */
#define I_TM0   0x10
#define I_TM1   0x20
#define W_EXT   0x01
#define W_TBL   0x02
#define W_TM0   0x04
#define W_TBH   0x08
#define W_TM1   0x10

#define PC_PULLUP 0x08   /* SDA has a pull-up (the .brick's port_pullup) */

static const uint8_t CYC[256] = {
    7,6,2,8,3,3,5,5, 3,2,2,2,4,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5, 4,2,2,2,4,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5, 3,2,2,2,3,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,
    6,6,2,8,3,3,5,5, 4,2,2,2,6,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,   /* JMP (ind) 6, as BrickEmuPy */
    2,6,2,6,3,3,3,3, 2,2,2,2,4,4,4,4,   2,6,2,6,4,4,4,4, 2,5,2,5,5,5,5,5,
    2,6,2,6,3,3,3,3, 2,2,2,2,4,4,4,4,   2,5,2,5,4,4,4,4, 2,4,2,4,4,4,4,4,
    2,6,2,8,3,3,5,5, 2,2,2,2,4,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,
    2,6,2,8,3,3,5,5, 2,2,2,2,4,4,6,6,   2,5,2,8,4,4,6,6, 2,4,2,7,4,4,7,7,
};

/* ---------------------------------------------------------------------------------------------------------------- */
/* EEPROM 24C16: 2 KB, page bits in the device byte (A0 | page << 1), 16-byte write pages                             */

enum { EE_IDLE, EE_CTRL, EE_WORD, EE_DATA, EE_READ };

static void ee_load(Ura *u) {
    u->ee.byte_out = u->eeprom[u->ee.addr]; u->ee.n = 0; u->ee.out = (u->ee.byte_out >> 7) & 1; u->ee.state = EE_READ;
}
static void ee_rise(Ura *u, int sda) {
    if (u->ee.state == EE_IDLE) return;
    if (u->ee.ack) { if (u->ee.reading && sda) u->ee.state = EE_IDLE; return; }   /* the CPU's NACK ends a read */
    if (u->ee.state != EE_READ) { u->ee.bits = (u->ee.bits << 1) | sda; u->ee.n++; }
}
static void ee_fall(Ura *u) {
    if (u->ee.state == EE_IDLE) { u->ee.out = 1; return; }
    if (u->ee.ack) { u->ee.ack = 0; u->ee.out = 1; if (u->ee.reading) ee_load(u); return; }
    if (u->ee.state == EE_READ) {
        if (++u->ee.n == 8) { u->ee.ack = 1; u->ee.out = 1; u->ee.addr = (uint16_t)((u->ee.addr + 1) & 0x7FF); return; }
        u->ee.out = (u->ee.byte_out >> (7 - u->ee.n)) & 1; return;
    }
    if (u->ee.n != 8) return;
    uint8_t b = (uint8_t)u->ee.bits; u->ee.bits = 0; u->ee.n = 0;
    switch (u->ee.state) {
    case EE_CTRL:
        if ((b & 0xF0) != 0xA0) { u->ee.state = EE_IDLE; return; }
        u->ee.page = (b >> 1) & 7;
        if (b & 1) { u->ee.reading = 1; u->ee.state = EE_READ; u->ee.ack = 1; u->ee.out = 0; return; }
        u->ee.reading = 0; u->ee.state = EE_WORD; break;
    case EE_WORD: u->ee.addr = (uint16_t)(u->ee.page << 8 | b); u->ee.state = EE_DATA; break;
    case EE_DATA:
        if (u->eeprom[u->ee.addr] != b) { u->eeprom[u->ee.addr] = b; u->eeprom_dirty = 1; }
        u->ee.addr = (uint16_t)((u->ee.addr & 0x7F0) | ((u->ee.addr + 1) & 0x0F)); break;
    }
    u->ee.out = 0; u->ee.ack = 1;
}
static void ee_lines(Ura *u) {
    const uint8_t dir = u->reg[R_PC_DIR], latch = u->reg[R_PC];
    const int scl = (dir & 4) ? (latch >> 2) & 1 : 1;
    const int sda = ((dir & 8) ? (latch >> 3) & 1 : 1) & u->ee.out;
    if (u->ee.scl && scl && u->ee.sda && !sda) { u->ee.state = EE_CTRL; u->ee.bits = 0; u->ee.n = 0; u->ee.out = 1; u->ee.ack = 0; }
    else if (u->ee.scl && scl && !u->ee.sda && sda) { u->ee.state = EE_IDLE; u->ee.out = 1; }
    else if (!u->ee.scl && scl) ee_rise(u, sda);
    else if (u->ee.scl && !scl) ee_fall(u);
    u->ee.scl = scl; u->ee.sda = sda;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* registers                                                                                                         */

static uint8_t port_read(const Ura *u, uint8_t attr, uint8_t dir, uint8_t latch, uint8_t input, uint8_t input_mask, uint8_t pullup) {
    return (uint8_t)((~dir & (input | (pullup & ~input_mask))) | (dir & latch & (pullup | ~attr)));
}

ConIr *ura_ir;
/* port B's direction and attribute registers have one bit for each two pins */
static uint8_t pairs(uint8_t v) { return (uint8_t)((v & 1) * 3 | (v & 2) * 6 | (v & 4) * 12 | (v & 8) * 24); }
static uint8_t port_b(Ura *u, uint8_t input) { return port_read(u, pairs(u->reg[R_PB_ATTR]), pairs(u->reg[R_PB_DIR]), u->reg[R_PB], input, 4, 0); }

static uint8_t reg_read(Ura *u, uint8_t r) {
    switch (r) {
    case R_PB:    return ura_ir ? port_b(u, conir_read(ura_ir, u->cycles * 4) ? 4 : 0) : u->reg[r];
    case R_INT:   return u->ireq;
    case R_TBASE: return (uint8_t)u->t1k;
    case R_PA:    return port_read(u, u->reg[R_PA_ATTR], u->reg[R_PA_DIR], u->reg[R_PA], u->keys & 7, 7, 0);
    case R_PC:    return port_read(u, u->reg[R_PC_ATTR], u->reg[R_PC_DIR], u->reg[R_PC], 0, u->ee.out ? 0 : 0x08, PC_PULLUP);
    case R_TM0L:  return (uint8_t)u->tm0;
    case R_TM0H:  return (uint8_t)(u->tm0 >> 8);
    case R_TM1L:  return (uint8_t)u->tm1;
    case R_TM1H:  return (uint8_t)(u->tm1 >> 8);
    case R_WAKE:  return u->wake_req;
    default:      return u->reg[r];
    }
}

static void reg_write(Ura *u, uint8_t r, uint8_t v) {
    switch (r) {
    case R_INT:     u->int_en = v; u->ireq = 0; return;
    case R_INT_CLR: u->ireq &= (uint8_t)~v; return;
    case R_CPU:     u->reg[r] = v; if ((v & 7) == 7) u->halted = 1; return;
    case R_TM0L:    u->tm0_reload = (u->tm0_reload & 0xFF00u) | v; return;
    case R_TM0H:    u->tm0_reload = (u->tm0_reload & 0xFFu) | (uint32_t)v << 8; u->tm0 = u->tm0_reload; return;
    case R_TM1L:    u->tm1_reload = (u->tm1_reload & 0xFF00u) | v; return;
    case R_TM1H:    u->tm1_reload = (u->tm1_reload & 0xFFu) | (uint32_t)v << 8; u->tm1 = u->tm1_reload; return;
    case R_WAKE:    u->wake_ctrl = v; u->wake_req &= v; return;
    case R_PC: case R_PC_DIR: u->reg[r] = v; ee_lines(u); return;
    case R_PB: case R_PB_DIR: case R_PB_ATTR: u->reg[r] = v; if (ura_ir) conir_pin(ura_ir, u->cycles * 4, port_b(u, 0) & 1); return;
    case 0x3E: {    /* P_AUX_Byte_Mirror: reads back with its bits in reverse order (sprites drawn facing the other way) */
        uint8_t b = (uint8_t)((v >> 4) | (v << 4));
        b = (uint8_t)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
        u->reg[r] = (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
        return;
    }
    case 0x3F:      u->reg[r] = (uint8_t)((v >> 4) | (v << 4)); return;   /* P_AUX_Nibble_Swap: reads back with its halves swapped */
    default:        u->reg[r] = v; return;
    }
}

#ifdef URA_TRACE   /* PC tools only (tools/dev/uratama/ura_trace.c): every ROM read, with its file offset */
void ura_trace_read(Ura *u, uint32_t offset, uint16_t a);
#define TRACE_ROM(o, a) ura_trace_read(u, (o), (a))
#else
#define TRACE_ROM(o, a)
#endif
INL uint8_t rd(Ura *u, uint16_t a) {
    if (a >= 0xC000) { TRACE_ROM(a & 0x7FFF, a); return u->rom[a & 0x7FFF]; }
    if (a >= 0x4000) { uint32_t o = ((uint32_t)(u->reg[R_BANK] & 0x0F) << 15) | (a & 0x7FFF); TRACE_ROM(o, a); return o < u->rom_len ? u->rom[o] : 0xFF; }
    if (a >= 0x3E00) return u->dram[a - 0x3E00];
    if (a >= 0x40) return a < 0x500 ? u->ram[a] : 0;
    return reg_read(u, (uint8_t)a);
}
INL void wr(Ura *u, uint16_t a, uint8_t v) {
    if (a >= 0x4000) return;
    if (a >= 0x3E00) { u->dram[a - 0x3E00] = v; return; }
    if (a >= 0x40) { if (a < 0x500) u->ram[a] = v; return; }
    reg_write(u, (uint8_t)a, v);
}
uint8_t ura_peek(Ura *u, uint16_t a) { return a < 0x40 ? u->reg[a] : rd(u, a); }

/* ---------------------------------------------------------------------------------------------------------------- */
/* time: the 1024 Hz time base (and timer 1 on the 32768 Hz crystal), timer 0 on the CPU clock                       */

#define TICK_CYCLES_X1024 URA_CLOCK_HZ     /* one 1024 Hz step = URA_CLOCK_HZ / 1024 cycles: kept times 1024 to stay exact */

static void flag(Ura *u, uint8_t irq, uint8_t wake) { u->ireq |= irq; u->wake_req |= wake; }

static void tick_1024(Ura *u) {
    static const uint16_t H[4] = {0x07, 0x01, 0x03, 0x00}, L[4] = {0x1FF, 0x7F, 0xFF, 0x3F};
    u->t1k++;
    const uint8_t tb = u->reg[R_TBASE];
    if (!(u->t1k & H[tb & 3])) flag(u, I_TBH, W_TBH);
    if (!(u->t1k & L[(tb >> 2) & 3])) flag(u, I_TBL, W_TBL);
}

/* The timers move on with every instruction, as BrickEmuPy's _timers_clock: timer 0 on the CPU clock counts the 4 MHz master clock
   (4 a CPU cycle), timer 1 on the crystal counts 32768 Hz. tm1_acc is what is left of the current 32 kHz count, in 1/32768 CPU
   cycles (a count is 1000000 of them), as BrickEmuPy's _TM1_counter. Then the 1024 Hz time base. */
static void advance(Ura *u, uint32_t cyc) {
    const uint8_t tc = u->reg[R_TCTL];
    if ((tc & 0x60) == 0x20) {
        u->tm0 += cyc * 4;
        while (u->tm0 > 0xFFFF) {
            u->tm0 -= 0x10000u - u->tm0_reload;
            flag(u, I_TM0, W_TM0);
            if ((u->reg[R_AUD0] & 0x48) == 0x48) u->tone_toggles++;
        }
    }
    if ((tc & 3) == 2) {
        int64_t c = (int32_t)u->tm1_acc - (int64_t)cyc * 32768;
        while (c <= 0) {
            c += 1000000;
            if (++u->tm1 > 0xFFFF) { u->tm1 -= 0x10000u - u->tm1_reload; flag(u, I_TM1, W_TM1); }
        }
        u->tm1_acc = (uint32_t)(int32_t)c;
    }
    while (u->cycles * 1024u >= u->next_tick) { u->next_tick += TICK_CYCLES_X1024; tick_1024(u); }
}

uint32_t ura_tone_hz(const Ura *u) {
    if ((u->reg[R_AUD0] & 0x48) != 0x48 || (u->reg[R_TCTL] & 0x60) != 0x20 || !u->reg[0x13]) return 0;   /* tone mode, volume (13) not 0 */
    const uint32_t period = 0x10000u - u->tm0_reload;   /* 4 MHz clocks per toggle: two toggles a wave */
    return period ? 4000000u / (2u * period) : 0;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* the 6502                                                                                                          */

#define FC 0x01
#define FZ 0x02
#define FI 0x04
#define FD 0x08
#define FB 0x10
#define FV 0x40
#define FN 0x80

INL void nz(Ura *u, uint8_t v) { u->p = (uint8_t)((u->p & ~(FN | FZ)) | (v & FN) | (v ? 0 : FZ)); }
INL void push(Ura *u, uint8_t v) { u->ram[0x100 + u->s] = v; u->s--; }
INL uint8_t pull(Ura *u) { u->s++; return u->ram[0x100 + u->s]; }

static void interrupt(Ura *u, uint16_t vec, int brk) {
    push(u, (uint8_t)(u->pc >> 8)); push(u, (uint8_t)u->pc); push(u, (uint8_t)((u->p & 0xCF) | (brk ? FB : 0)));   /* bit 5 pushed as 0, as PHP */
    u->p |= FI;
    u->pc = (uint16_t)(rd(u, vec) | rd(u, (uint16_t)(vec + 1)) << 8);
}

/* ADC / SBC as BrickEmuPy's SPLB32 core has them: in decimal mode N, V and Z come from the decimal result (not the 6502's binary
   one), and the game runs right in BrickEmuPy (its BCD clock and counters). The lockstep check: tools/dev/uratama/cmp_brick.py. */
INL void adc(Ura *u, uint8_t m) {
    const int a = u->a, c = u->p & FC;
    int r = a + m + c;
    const int dec = (u->p & FD) != 0;
    if (dec && (a & 0x0F) + (m & 0x0F) + c > 9) r += 6;
    const int v = ((~(a ^ m) & (a ^ r)) >> 7) & 1, n = (r >> 7) & 1;
    if (dec && r > 0x99) r += 0x60;
    u->a = (uint8_t)r;
    u->p = (uint8_t)((u->p & ~(FC | FZ | FN | FV)) | (r > 255 ? FC : 0) | (!(r & 0xFF) ? FZ : 0) | (n ? FN : 0) | (v ? FV : 0));
}
INL void sbc(Ura *u, uint8_t m) {
    const int a = u->a, c = u->p & FC;
    int r = a - m - (1 - c);
    if (u->p & FD) {
        if ((a & 0x0F) - (m & 0x0F) - (1 - c) < 0) r -= 6;
        if (r < 0) r -= 0x60;
    }
    const int v = (((a ^ m) & (a ^ r)) >> 7) & 1, n = (r >> 7) & 1;
    u->a = (uint8_t)r;
    u->p = (uint8_t)((u->p & ~(FC | FZ | FN | FV)) | (r >= 0 ? FC : 0) | (!(r & 0xFF) ? FZ : 0) | (n ? FN : 0) | (v ? FV : 0));
}
INL void cmp(Ura *u, uint8_t r, uint8_t m) { u->p = (uint8_t)((u->p & ~FC) | (r >= m ? FC : 0)); nz(u, (uint8_t)(r - m)); }

#ifdef URA_TRACE
extern int ura_trace_fetching;
INL uint8_t fetch(Ura *u) { ura_trace_fetching = 1; const uint8_t v = rd(u, u->pc++); ura_trace_fetching = 0; return v; }
#else
INL uint8_t fetch(Ura *u) { return rd(u, u->pc++); }
#endif
INL uint16_t fetch16(Ura *u) { uint8_t lo = fetch(u); return (uint16_t)(lo | fetch(u) << 8); }

static unsigned step(Ura *u) {
    const uint16_t pc0 = u->pc;
    const uint8_t op = fetch(u);
    unsigned cy = CYC[op];
    uint16_t ea = 0; uint8_t m, t;
    /* operand address by the opcode's addressing mode (the standard 6502 layout) */
#define ZP()   (ea = fetch(u))
#define ZPX()  (ea = (uint8_t)(fetch(u) + u->x))
#define ZPY()  (ea = (uint8_t)(fetch(u) + u->y))
#define ABS()  (ea = fetch16(u))
#define ABX()  { uint16_t b_ = fetch16(u); ea = (uint16_t)(b_ + u->x); cy += ((b_ ^ ea) & 0xFF00) != 0; }
#define ABY()  { uint16_t b_ = fetch16(u); ea = (uint16_t)(b_ + u->y); cy += ((b_ ^ ea) & 0xFF00) != 0; }
#define ABXW() (ea = (uint16_t)(fetch16(u) + u->x))
#define ABYW() (ea = (uint16_t)(fetch16(u) + u->y))
#define INX()  { uint8_t z_ = (uint8_t)(fetch(u) + u->x); ea = (uint16_t)(rd(u, z_) | rd(u, (uint8_t)(z_ + 1)) << 8); }
#define INY()  { uint8_t z_ = fetch(u); uint16_t b_ = (uint16_t)(rd(u, z_) | rd(u, (uint8_t)(z_ + 1)) << 8); ea = (uint16_t)(b_ + u->y); cy += ((b_ ^ ea) & 0xFF00) != 0; }
#define INYW() { uint8_t z_ = fetch(u); ea = (uint16_t)((rd(u, z_) | rd(u, (uint8_t)(z_ + 1)) << 8) + u->y); }
#define BR(cond) { int8_t o_ = (int8_t)fetch(u); if (cond) { uint16_t d_ = (uint16_t)(u->pc + o_); cy += 1 + (((d_ ^ u->pc) & 0xFF00) != 0); u->pc = d_; } }
    switch (op) {
    /* loads */
    case 0xA9: u->a = fetch(u); nz(u, u->a); break;
    case 0xA5: ZP();  u->a = rd(u, ea); nz(u, u->a); break;
    case 0xB5: ZPX(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xAD: ABS(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xBD: ABX(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xB9: ABY(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xA1: INX(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xB1: INY(); u->a = rd(u, ea); nz(u, u->a); break;
    case 0xA2: u->x = fetch(u); nz(u, u->x); break;
    case 0xA6: ZP();  u->x = rd(u, ea); nz(u, u->x); break;
    case 0xB6: ZPY(); u->x = rd(u, ea); nz(u, u->x); break;
    case 0xAE: ABS(); u->x = rd(u, ea); nz(u, u->x); break;
    case 0xBE: ABY(); u->x = rd(u, ea); nz(u, u->x); break;
    case 0xA0: u->y = fetch(u); nz(u, u->y); break;
    case 0xA4: ZP();  u->y = rd(u, ea); nz(u, u->y); break;
    case 0xB4: ZPX(); u->y = rd(u, ea); nz(u, u->y); break;
    case 0xAC: ABS(); u->y = rd(u, ea); nz(u, u->y); break;
    case 0xBC: ABX(); u->y = rd(u, ea); nz(u, u->y); break;
    /* stores */
    case 0x85: ZP();  wr(u, ea, u->a); break;
    case 0x95: ZPX(); wr(u, ea, u->a); break;
    case 0x8D: ABS(); wr(u, ea, u->a); break;
    case 0x9D: ABXW(); wr(u, ea, u->a); break;
    case 0x99: ABYW(); wr(u, ea, u->a); break;
    case 0x81: INX(); wr(u, ea, u->a); break;
    case 0x91: INYW(); wr(u, ea, u->a); break;
    case 0x86: ZP();  wr(u, ea, u->x); break;
    case 0x96: ZPY(); wr(u, ea, u->x); break;
    case 0x8E: ABS(); wr(u, ea, u->x); break;
    case 0x84: ZP();  wr(u, ea, u->y); break;
    case 0x94: ZPX(); wr(u, ea, u->y); break;
    case 0x8C: ABS(); wr(u, ea, u->y); break;
    /* transfers, stack, flags */
    case 0xAA: u->x = u->a; nz(u, u->x); break;
    case 0xA8: u->y = u->a; nz(u, u->y); break;
    case 0x8A: u->a = u->x; nz(u, u->a); break;
    case 0x98: u->a = u->y; nz(u, u->a); break;
    case 0xBA: u->x = u->s; nz(u, u->x); break;
    case 0x9A: u->s = u->x; break;
    case 0x48: push(u, u->a); break;
    case 0x68: u->a = pull(u); nz(u, u->a); break;
    case 0x08: push(u, (uint8_t)(u->p & 0xCF)); break;   /* the unused bits pushed as 0 (as BrickEmuPy's SPLB32) */
    case 0x28: u->p = (uint8_t)((pull(u) & ~FB) | 0x20); break;
    case 0x18: u->p &= (uint8_t)~FC; break;
    case 0x38: u->p |= FC; break;
    case 0x58: u->p &= (uint8_t)~FI; break;
    case 0x78: u->p |= FI; break;
    case 0xB8: u->p &= (uint8_t)~FV; break;
    case 0xD8: u->p &= (uint8_t)~FD; break;
    case 0xF8: u->p |= FD; break;
    case 0xEA: break;
    /* logic and arithmetic */
#define ALU(I, Z, ZX, A, AX, AY, IX, IY, DO) \
    case I:  m = fetch(u); DO; break; \
    case Z:  ZP();  m = rd(u, ea); DO; break; \
    case ZX: ZPX(); m = rd(u, ea); DO; break; \
    case A:  ABS(); m = rd(u, ea); DO; break; \
    case AX: ABX(); m = rd(u, ea); DO; break; \
    case AY: ABY(); m = rd(u, ea); DO; break; \
    case IX: INX(); m = rd(u, ea); DO; break; \
    case IY: INY(); m = rd(u, ea); DO; break;
    ALU(0x09, 0x05, 0x15, 0x0D, 0x1D, 0x19, 0x01, 0x11, { u->a |= m; nz(u, u->a); })
    ALU(0x29, 0x25, 0x35, 0x2D, 0x3D, 0x39, 0x21, 0x31, { u->a &= m; nz(u, u->a); })
    ALU(0x49, 0x45, 0x55, 0x4D, 0x5D, 0x59, 0x41, 0x51, { u->a ^= m; nz(u, u->a); })
    ALU(0x69, 0x65, 0x75, 0x6D, 0x7D, 0x79, 0x61, 0x71, adc(u, m))
    ALU(0xE9, 0xE5, 0xF5, 0xED, 0xFD, 0xF9, 0xE1, 0xF1, sbc(u, m))
    ALU(0xC9, 0xC5, 0xD5, 0xCD, 0xDD, 0xD9, 0xC1, 0xD1, cmp(u, u->a, m))
#undef ALU
    case 0xE0: cmp(u, u->x, fetch(u)); break;
    case 0xE4: ZP();  cmp(u, u->x, rd(u, ea)); break;
    case 0xEC: ABS(); cmp(u, u->x, rd(u, ea)); break;
    case 0xC0: cmp(u, u->y, fetch(u)); break;
    case 0xC4: ZP();  cmp(u, u->y, rd(u, ea)); break;
    case 0xCC: ABS(); cmp(u, u->y, rd(u, ea)); break;
    case 0x24: ZP();  m = rd(u, ea); u->p = (uint8_t)((u->p & ~(FN | FV | FZ)) | (m & (FN | FV)) | ((u->a & m) ? 0 : FZ)); break;
    case 0x2C: ABS(); m = rd(u, ea); u->p = (uint8_t)((u->p & ~(FN | FV | FZ)) | (m & (FN | FV)) | ((u->a & m) ? 0 : FZ)); break;
    /* shifts and read-modify-write */
#define RMW(OA, Z, ZX, A, AX, BODY) \
    case OA: t = u->a; BODY; u->a = t; break; \
    case Z:  ZP();  t = rd(u, ea); BODY; wr(u, ea, t); break; \
    case ZX: ZPX(); t = rd(u, ea); BODY; wr(u, ea, t); break; \
    case A:  ABS(); t = rd(u, ea); BODY; wr(u, ea, t); break; \
    case AX: ABXW(); t = rd(u, ea); BODY; wr(u, ea, t); break;
    RMW(0x0A, 0x06, 0x16, 0x0E, 0x1E, { u->p = (uint8_t)((u->p & ~FC) | (t >> 7)); t = (uint8_t)(t << 1); nz(u, t); })
    RMW(0x4A, 0x46, 0x56, 0x4E, 0x5E, { u->p = (uint8_t)((u->p & ~FC) | (t & 1)); t >>= 1; nz(u, t); })
    RMW(0x2A, 0x26, 0x36, 0x2E, 0x3E, { uint8_t c_ = u->p & FC; u->p = (uint8_t)((u->p & ~FC) | (t >> 7)); t = (uint8_t)((t << 1) | c_); nz(u, t); })
    RMW(0x6A, 0x66, 0x76, 0x6E, 0x7E, { uint8_t c_ = u->p & FC; u->p = (uint8_t)((u->p & ~FC) | (t & 1)); t = (uint8_t)((t >> 1) | (c_ << 7)); nz(u, t); })
#undef RMW
#define INCDEC(Z, ZX, A, AX, D) \
    case Z:  ZP();  m = (uint8_t)(rd(u, ea) + (D)); nz(u, m); wr(u, ea, m); break; \
    case ZX: ZPX(); m = (uint8_t)(rd(u, ea) + (D)); nz(u, m); wr(u, ea, m); break; \
    case A:  ABS(); m = (uint8_t)(rd(u, ea) + (D)); nz(u, m); wr(u, ea, m); break; \
    case AX: ABXW(); m = (uint8_t)(rd(u, ea) + (D)); nz(u, m); wr(u, ea, m); break;
    INCDEC(0xC6, 0xD6, 0xCE, 0xDE, -1)
    INCDEC(0xE6, 0xF6, 0xEE, 0xFE, 1)
#undef INCDEC
    case 0xCA: u->x--; nz(u, u->x); break;
    case 0x88: u->y--; nz(u, u->y); break;
    case 0xE8: u->x++; nz(u, u->x); break;
    case 0xC8: u->y++; nz(u, u->y); break;
    /* control flow */
    case 0x4C: u->pc = fetch16(u); break;
    case 0x6C: { uint16_t p_ = fetch16(u); u->pc = (uint16_t)(rd(u, p_) | rd(u, (uint16_t)((p_ & 0xFF00) | ((p_ + 1) & 0xFF))) << 8); } break;
    case 0x20: { uint16_t d_ = fetch16(u); uint16_t r_ = (uint16_t)(u->pc - 1); push(u, (uint8_t)(r_ >> 8)); push(u, (uint8_t)r_); u->pc = d_; } break;
    case 0x60: { uint8_t lo = pull(u); uint8_t hi = pull(u); u->pc = (uint16_t)((lo | hi << 8) + 1); } break;
    case 0x40: { u->p = (uint8_t)((pull(u) & ~FB) | 0x20); uint8_t lo = pull(u); uint8_t hi = pull(u); u->pc = (uint16_t)(lo | hi << 8); } break;
    case 0x00: u->pc++; interrupt(u, 0xFFFE, 1); break;
    case 0x10: BR(!(u->p & FN)) break;
    case 0x30: BR(u->p & FN) break;
    case 0x50: BR(!(u->p & FV)) break;
    case 0x70: BR(u->p & FV) break;
    case 0x90: BR(!(u->p & FC)) break;
    case 0xB0: BR(u->p & FC) break;
    case 0xD0: BR(!(u->p & FZ)) break;
    case 0xF0: BR(u->p & FZ) break;
    default:   /* an opcode the game never uses: stop, so the bug shows */
        u->crashed = 1; u->crash_op = op; u->crash_pc = pc0; u->pc = pc0; return 0;
    }
#undef ZP
#undef ZPX
#undef ZPY
#undef ABS
#undef ABX
#undef ABY
#undef ABXW
#undef ABYW
#undef INX
#undef INY
#undef INYW
#undef BR
    return cy;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* the machine                                                                                                       */

void ura_reset(Ura *u) {
    memset(u->reg, 0, sizeof u->reg);
    u->reg[0x0E] = 0x80;   /* the 32768 Hz clock on (BrickEmuPy's reset); the LCD shows nothing until the game turns it on ($24) */
    u->reg[0x04] = 2;      /* CPU clock divider 2 */
    u->ireq = u->int_en = u->wake_ctrl = u->wake_req = 0; u->halted = 0;
    u->t1k = 0; u->tm0 = u->tm1 = 0; u->tm0_reload = u->tm1_reload = 0; u->tm1_acc = 0; u->tm0_sync = u->cycles;
    u->next_tick = u->cycles * 1024u + 1;   /* the first time-base step comes with the first instruction (as BrickEmuPy) */
    u->ee.scl = u->ee.sda = 1; u->ee.state = EE_IDLE; u->ee.out = 1; u->ee.ack = 0;
    u->a = u->x = u->y = 0; u->s = 0xFF; u->p = 0x24; u->crashed = 0;
    u->pc = (uint16_t)(rd(u, 0xFFFC) | rd(u, 0xFFFD) << 8);
}

void ura_init(Ura *u, const uint8_t *rom, uint32_t len) {
    uint8_t keep[URA_EEPROM]; memcpy(keep, u->eeprom, sizeof keep);
    memset(u, 0, sizeof *u);
    memcpy(u->eeprom, keep, sizeof keep);
    u->rom = rom; u->rom_len = len;
    ura_reset(u);
}

void ura_set_keys(Ura *u, uint8_t keys) {
    if ((keys ^ u->keys) & 7) u->wake_req |= W_EXT;   /* a key change wakes a halted CPU (port A) */
    u->keys = keys & 7;
}

/* Runs up to a target that moves on by `cycles` each call: asleep, the core jumps to the next time-base step and can pass the target by
   up to ~976 cycles, and that time is owed by the next call. (Counted from the current cycle each call, the board's 1000-cycle passes
   ran the game 1.8x real speed, 13 December.) The target is kept in tm0_sync, no longer used for timer 0. */
void ura_run(Ura *u, uint32_t cycles) {
    if (u->tm0_sync + 100000u < u->cycles) u->tm0_sync = u->cycles;   /* (a target far behind: a new or loaded machine) */
    u->tm0_sync += cycles;
    const uint64_t end = u->tm0_sync;
    while (u->cycles < end && !u->crashed) {
        if (u->halted) {                                  /* asleep: jump to the next time-base step */
            if (u->wake_ctrl & u->wake_req) { u->halted = 0; u->reg[R_CPU] = 2; continue; }
            uint64_t next = (u->next_tick + 1023u) / 1024u;
            if (next <= u->cycles) next = u->cycles + 1;
            const uint32_t d = (uint32_t)(next - u->cycles);
            u->cycles = next;
            advance(u, d);
            continue;
        } else {
            if (!(u->p & FI) && (u->ireq & u->int_en)) interrupt(u, 0xFFFE, 0);   /* no cycles of its own, as BrickEmuPy (cmp_brick.py, cmp_free.py) */
            const unsigned cyc = step(u);
            u->cycles += cyc; u->instr++;
            advance(u, cyc);
        }
    }
}

/* P_LCD_Ctrl1 ($24): bit 0 on, bit 2 every dot on, bit 3 every dot off (BrickEmuPy's get_VRAM): 1 = shows the LCD RAM, 2 = all on, 0 = blank */
static int lcd_mode(const Ura *u) {
    const uint8_t c = u->reg[0x24];
    if (!(u->reg[0x0E] & 0x80)) return 0;
    if ((c & 0x0D) == 0x01) return 1;
    return (c & 0x04) ? 2 : 0;
}

void ura_picture(const Ura *u, uint8_t *out) {
    const int mode = lcd_mode(u);
    for (int y = 0; y < URA_H; y++)
        for (int x = 0; x < URA_W; x++) {
            const uint16_t d = URA_DOT[y][x];
            out[y * URA_W + x] = mode == 1 ? (u->dram[d >> 3] >> (d & 7)) & 1 : mode == 2;
        }
}

void ura_icons(const Ura *u, uint8_t *out) {
    const int mode = lcd_mode(u);
    for (int i = 0; i < 5; i++) out[i] = mode == 1 ? (u->dram[114] >> (3 + i)) & 1 : mode == 2;          /* top row, left to right */
    for (int i = 0; i < 5; i++) out[5 + i] = mode == 1 ? (u->dram[119] >> (7 - i)) & 1 : mode == 2;      /* bottom row, left to right */
}

const uint8_t *ura_icon_row(int icon, int row) { return URA_ICON_ART[icon % URA_ICONS][row % 48]; }

/* a saved game: "URA1", then the struct as it is (the ROM pointer is put back on load) */
uint32_t ura_state_size(void) { return 4 + (uint32_t)sizeof(Ura); }
void ura_state_save(const Ura *u, uint8_t *out) { memcpy(out, "URA1", 4); memcpy(out + 4, u, sizeof(Ura)); }
int ura_state_load(Ura *u, const uint8_t *in, uint32_t size) {
    if (size != ura_state_size() || memcmp(in, "URA1", 4)) return 0;
    const uint8_t *rom = u->rom; const uint32_t len = u->rom_len;
    memcpy(u, in + 4, sizeof(Ura));
    u->rom = rom; u->rom_len = len; u->crashed = 0;
    return 1;
}
