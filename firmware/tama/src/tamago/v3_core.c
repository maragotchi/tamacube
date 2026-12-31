/* Tamagotchi Connection v3 core (see v3_core.h). The register model is BrickEmuPy's cores/SPLB32.py, kept line for line where it
 * matters (port reads, timers, the 1024 Hz time base, interrupt flags), so behaviour can be checked against it. */
#include "v3_core.h"
#include <string.h>

#ifdef ARDUINO
/* The firmware is built with -Os -fno-jump-tables: without a table the opcode switch is a chain of compares, some 100 of them for an
 * average instruction (the board ran 0.8 to 1.1 M instructions a second, 17 December). As tamago_core.c. */
#pragma GCC optimize("O2", "jump-tables", "tree-switch-conversion")
#include <esp_attr.h>
#define V3_HOT /* not IRAM_ATTR: with the m!x in the app the instruction RAM is full (the link fails); from flash it is fast enough */
#else
#define V3_HOT
#endif

enum { PA, PB, PC_, PD };
static const uint8_t PULLUP[4] = { 0, 0, 0, 6 };   /* the brick file: port D pull-ups (the EEPROM's SDA and SCL) */

/* timer arithmetic in 1/128 master cycles: 4 MHz / 32768 = 122.0703125 cycles = 15625 / 128 */
#define SUB128   15625
#define T1K128   (SUB128 * 32)                   /* the 1024 Hz time base */

#define FC 0x01
#define FZ 0x02
#define FI 0x04
#define FD 0x08
#define FB 0x10
#define FV 0x40
#define FN 0x80

ConIr *v3_ir;
static uint8_t port_read(const V3 *t, int p)
{
    uint8_t in1 = t->pin1[p] | (p == PA ? t->keys : 0);
    if (p == PB && v3_ir && conir_read(v3_ir, t->cycles)) in1 |= 4;
    return (uint8_t)((~t->pdir[p] & (in1 | (PULLUP[p] & ~t->pin0[p]))) | (t->pdir[p] & t->platch[p] & (PULLUP[p] | ~t->pattr[p])));
}
static uint8_t bexp(uint8_t v) { return (uint8_t)(((v & 1) * 3) | ((v & 2) * 6) | ((v & 4) * 12) | ((v & 8) * 24)); }

/* ---- 24C08 on port D: SDA mask 2, SCL mask 1, device address A0 (HT24LC08.py) ---- */
static void ee_pin(V3 *t, int level)
{
    t->pin0[PD] &= (uint8_t)~2; t->pin1[PD] &= (uint8_t)~2;
    if (level == 0) t->pin0[PD] |= 2; else if (level == 1) t->pin1[PD] |= 2;
}
static void ee_port(V3 *t)
{
    uint8_t v = port_read(t, PD), pscl = t->ee.scl, psda = t->ee.sda;
    t->ee.scl = v & 1; t->ee.sda = v & 2;
    if (!t->ee.scl || (pscl == t->ee.scl && psda == t->ee.sda)) return;
    if (psda > t->ee.sda) { t->ee.state = 1; t->ee.bits = 0; t->ee.ack = 0; ee_pin(t, -1); return; }   /* start */
    if (psda < t->ee.sda) { t->ee.state = 0; t->ee.ack = 0; return; }                               /* stop */
    if (t->ee.ack) { ee_pin(t, 0); t->ee.ack = 0; return; }
    if (t->ee.state == 4) {
        if (t->ee.bits < 8) { ee_pin(t, (t->ee.tx >> (7 - t->ee.bits)) & 1 ? -1 : 0); t->ee.bits++; }
        else { t->ee.addr = (t->ee.addr + 1) % 1024; t->ee.tx = t->eeprom[t->ee.addr]; t->ee.bits = 0; }
        return;
    }
    ee_pin(t, -1);
    t->ee.rx = (uint8_t)(t->ee.rx << 1 | (t->ee.sda != 0));
    if (++t->ee.bits < 8) return;
    t->ee.bits = 0;
    if (t->ee.state == 1) {
        if ((t->ee.rx & 0xF8) == 0xA0) {
            t->ee.ack = 1; t->ee.addr = ((t->ee.rx & 7u) >> 1) * 256 + t->ee.addr % 256;
            if (t->ee.rx & 1) { t->ee.state = 4; t->ee.tx = t->eeprom[t->ee.addr]; } else t->ee.state = 2;
        } else t->ee.state = 0;
    } else if (t->ee.state == 2) { t->ee.ack = 1; t->ee.addr = t->ee.addr - t->ee.addr % 256 + t->ee.rx; t->ee.state = 3; }
    else if (t->ee.state == 3) {
        t->ee.ack = 1;
        if (t->eeprom[t->ee.addr] != t->ee.rx) { t->eeprom[t->ee.addr] = t->ee.rx; t->eeprom_dirty = 1; }
        t->ee.addr = t->ee.addr - t->ee.addr % 16 + (t->ee.addr + 1) % 16;
    }
}

/* ---- sound: a channel in tone mode (ctrl bit 6) flips on timer 0 (ctrl bit 3) or timer 1 (bit 4) overflows; data = volume ---- */
static uint32_t timer_hz(const V3 *t, int which)
{
    uint8_t src = which ? (t->timer_ctrl & 0x03) : (t->timer_ctrl & 0x60) >> 5;   /* 1 = system clock, 2 = 32768 Hz */
    uint32_t period = 0x10000u - (which ? t->tm1_reload : t->tm0_reload);
    if (!period) return 0;
    if (src == 1) return V3_CLOCK_HZ / period;
    if (src == 2) return 32768u / period;
    return 0;
}
static void tone_update(V3 *t, int ch)
{
    static const uint8_t none = 0;
    (void)none;
    if (!t->on_tone) return;
    uint8_t c = t->aud_ctrl[ch];
    uint32_t hz = 0;
    if ((c & 0x40) && t->aud_data[ch]) {
        uint32_t ov = (c & 0x08) ? timer_hz(t, 0) : (c & 0x10) ? timer_hz(t, 1) : 0;
        hz = ov / 2;
    }
    t->on_tone(t, ch, hz, t->aud_data[ch]);
}

static void do_nmi(V3 *t);

static void sync(V3 *t);
static uint8_t io_read(V3 *t, uint8_t r)
{
    sync(t);   /* the timers, flags and time base as they are at this instruction */
    switch (r) {
    case 0x00: return t->bank;
    case 0x01: return t->ireq;
    case 0x04: return t->cpu_div;
    case 0x08: return port_read(t, PA);
    case 0x0A: return port_read(t, PB);
    case 0x0B: return port_read(t, PC_);
    case 0x09: return port_read(t, PD);
    case 0x0C: return (uint8_t)t->t1khz;
    case 0x0F: return t->timer_ctrl;
    case 0x10: return (uint8_t)t->tm0; case 0x11: return (uint8_t)(t->tm0 >> 8);
    case 0x14: return (uint8_t)t->tm1; case 0x15: return (uint8_t)(t->tm1 >> 8);
    case 0x12: return t->aud_ctrl[0]; case 0x16: return t->aud_ctrl[1]; case 0x17: return t->aud_data[1];
    case 0x18: return t->wakereq;
    case 0x24: return t->lcd_ctrl1;
    case 0x38: return (uint8_t)(t->nmireq | (t->nmi_ctrl & 0x80));
    case 0x3E: return t->mirror;
    case 0x3F: return t->nibble;
    }
    return 0;
}
static void ir_pin(V3 *t) { if (v3_ir) conir_pin(v3_ir, t->cycles, port_read(t, PC_) & 4); }
static void io_write_reg(V3 *t, uint8_t r, uint8_t v);
static int32_t next_event(const V3 *t);
static void io_write(V3 *t, uint8_t r, uint8_t v)
{
    sync(t);
    io_write_reg(t, r, v);
    t->budget = next_event(t);   /* the write may have changed a timer, its source or the time base */
}
static void io_write_reg(V3 *t, uint8_t r, uint8_t v)
{
    switch (r) {
    case 0x00: t->bank = v & 0x0F; break;
    case 0x01: t->int_ctrl = v; t->ireq = 0; break;
    case 0x02: t->ireq &= (uint8_t)~v; break;
    case 0x04: if ((v & 7) == 7) t->cpu_on = 0; else t->cpu_div = v & 7; break;
    case 0x0E: t->clk32k = v & 0x80; break;
    case 0x06: t->pattr[PA] = v; break; case 0x07: t->pdir[PA] = v; break; case 0x08: t->platch[PA] = v; break;
    case 0x28: t->pattr[PB] = bexp(v); break; case 0x29: t->pdir[PB] = bexp(v); break; case 0x0A: t->platch[PB] = v; break;
    case 0x2A: t->pattr[PC_] = v; ir_pin(t); break; case 0x2B: t->pdir[PC_] = v; ir_pin(t); break; case 0x0B: t->platch[PC_] = v; ir_pin(t); break;
    case 0x2C: t->pattr[PD] = v & 0x3F; ee_port(t); break;
    case 0x2D: t->pdir[PD] = v & 0x3F; ee_port(t); break;
    case 0x09: t->platch[PD] = v & 0x3F; ee_port(t); break;
    case 0x24: t->lcd_ctrl1 = v; break;
    case 0x38: t->nmi_ctrl = v; t->nmireq &= v; break;
    case 0x18: t->wake_ctrl = v; t->wakereq &= v; break;
    case 0x0C: t->timebase = v; break;
    case 0x0F: t->timer_ctrl = v; tone_update(t, 0); tone_update(t, 1); break;
    case 0x10: t->tm0_reload = (t->tm0_reload & 0xFF00) | v; break;
    case 0x11: t->tm0_reload = (t->tm0_reload & 0xFF) | (uint32_t)v << 8; t->tm0 = t->tm0_reload; tone_update(t, 0); tone_update(t, 1); break;
    case 0x14: t->tm1_reload = (t->tm1_reload & 0xFF00) | v; break;
    case 0x15: t->tm1_reload = (t->tm1_reload & 0xFF) | (uint32_t)v << 8; t->tm1 = t->tm1_reload; tone_update(t, 0); tone_update(t, 1); break;
    case 0x12: t->aud_ctrl[0] = v; break;
    case 0x13: t->aud_data[0] = v; tone_update(t, 0); break;
    case 0x16: t->aud_ctrl[1] = v; break;
    case 0x17: t->aud_data[1] = v; tone_update(t, 1); break;
    case 0x3E: { uint8_t b = (uint8_t)((v & 0xF0) >> 4 | (v & 0x0F) << 4); b = (uint8_t)((b & 0xCC) >> 2 | (b & 0x33) << 2);
                 t->mirror = (uint8_t)((b & 0xAA) >> 1 | (b & 0x55) << 1); } break;
    case 0x3F: t->nibble = (uint8_t)((v & 0x0F) << 4 | (v & 0xF0) >> 4); break;
    }
}

static inline uint8_t rd(V3 *t, uint16_t a)
{
    if (a >= 0xC000) return t->fixed[a - 0xC000u];
    if (a >= 0x4000) return t->rom[(((uint32_t)t->bank << 15) | (a & 0x7FFFu)) & (V3_ROM_SIZE - 1)];
    if (a >= 0x3E00) return t->lcd[a - 0x3E00];
    if (a >= 0x40 && a < 0x500) return t->ram[a];
    if (a < 0x40) return io_read(t, (uint8_t)a);
    return 0;
}
static inline void wr(V3 *t, uint16_t a, uint8_t v)
{
    if (a >= 0x40 && a < 0x500) { t->ram[a] = v; return; }
    if (a < 0x40) { io_write(t, (uint8_t)a, v); return; }
    if (a >= 0x3E00 && a < 0x4000) t->lcd[a - 0x3E00] = v;
}

static void timers(V3 *t, uint32_t ex)
{
    static const uint16_t tbh[4] = { 0x07, 0x01, 0x03, 0x00 }, tbl[4] = { 0x1FF, 0x7F, 0xFF, 0x3F };
    const int64_t ex128 = (int64_t)ex * 128;
    if (t->timer_ctrl & 0x60) {
        uint8_t m = t->timer_ctrl & 0x60;
        if (m == 0x20) t->tm0 += ex;
        else if (m == 0x40) { t->tm0_cnt -= ex128; while (t->tm0_cnt <= 0) { t->tm0_cnt += SUB128; t->tm0++; } }
        while (t->tm0 > 0xFFFF) { t->tm0 -= 0x10000u - t->tm0_reload; t->ireq |= 0x10; t->wakereq |= 0x04; }
    }
    if (t->timer_ctrl & 0x03) {
        uint8_t m = t->timer_ctrl & 0x03;
        if (m == 0x01) t->tm1 += ex;
        else if (m == 0x02) { t->tm1_cnt -= ex128; while (t->tm1_cnt <= 0) { t->tm1_cnt += SUB128; t->tm1++; } }
        while (t->tm1 > 0xFFFF) {
            t->tm1 -= 0x10000u - t->tm1_reload; t->ireq |= 0x20; t->wakereq |= 0x10; t->nmireq |= 0x02;
            if (t->nmi_ctrl & 0x02) do_nmi(t);
        }
    }
    t->t1khz_cnt -= ex128;
    while (t->t1khz_cnt <= 0) {
        t->t1khz_cnt += T1K128; t->t1khz++;
        if (!(t->t1khz & tbh[t->timebase & 3])) { t->ireq |= 0x08; t->wakereq |= 0x08; }
        if (!(t->t1khz & tbl[(t->timebase >> 2) & 3])) { t->ireq |= 0x04; t->wakereq |= 0x02; }
    }
}

/* The timers are not stepped after every instruction: the cycles collect in pend, and they are handed over (sync) when budget runs out,
 * that is at the instruction where a timer can overflow or the time base can tick, and before any register is read or written. The
 * flags and counters are then the same, at the same instruction, as when they were stepped each time (checked on the PC, 17 December). */
static uint32_t cycles_to(int64_t cnt, uint32_t steps)   /* master cycles until a 1/128-cycle counter has ticked `steps` more times */
{
    int64_t need = cnt + (int64_t)(steps - 1) * SUB128;
    return need <= 0 ? 1 : (uint32_t)((need + 127) / 128);
}
static int32_t next_event(const V3 *t)
{
    uint32_t e = 0x40000000u;
    uint8_t m0 = t->timer_ctrl & 0x60, m1 = t->timer_ctrl & 0x03;
    if (m0 == 0x20) e = 0x10000u - t->tm0 < e ? 0x10000u - t->tm0 : e;
    else if (m0 == 0x40) { uint32_t c = cycles_to(t->tm0_cnt, 0x10000u - t->tm0); if (c < e) e = c; }
    if (m1 == 0x01) e = 0x10000u - t->tm1 < e ? 0x10000u - t->tm1 : e;
    else if (m1 == 0x02) { uint32_t c = cycles_to(t->tm1_cnt, 0x10000u - t->tm1); if (c < e) e = c; }
    int64_t k = t->t1khz_cnt;
    uint32_t c = k <= 0 ? 1 : (uint32_t)((k + 127) / 128);
    if (c < e) e = c;
    return (int32_t)(e ? e : 1);
}
static void sync(V3 *t)
{
    if (t->pend) { uint32_t p = t->pend; t->pend = 0; timers(t, p); }
    t->budget = next_event(t);
}

#define PUSH(v) (t->ram[0x100 + t->s--] = (uint8_t)(v))
#define PULL()  (t->ram[0x100 + ++t->s])
static void interrupt(V3 *t, uint16_t vec, int brk)
{
    PUSH(t->pc >> 8); PUSH(t->pc & 0xFF); PUSH((t->p | 0x20 | (brk ? FB : 0)) & (brk ? 0xFF : (uint8_t)~FB));
    if (vec == 0xFFFE) t->p |= FI;      /* BrickEmuPy's NMI leaves I alone */
    t->pc = (uint16_t)(rd(t, vec) | rd(t, (uint16_t)(vec + 1)) << 8);
}
static void do_nmi(V3 *t) { if ((t->nmi_ctrl & 0x80) && t->cpu_on) interrupt(t, 0xFFFA, 0); }

static const uint8_t CYC[256] = {
    7,6,2,2,2,3,5,2,3,2,2,2,2,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2, 6,6,2,2,3,3,5,2,4,2,2,2,4,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2,
    6,6,2,2,2,3,5,2,3,2,2,2,3,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2, 6,6,2,2,2,3,5,2,4,2,2,2,5,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2,
    2,6,2,2,3,3,3,2,2,2,2,2,4,4,4,2, 2,6,2,2,4,4,4,2,2,5,2,2,2,5,2,2, 2,6,2,2,3,3,3,2,2,2,2,2,4,4,4,2, 2,5,2,2,4,4,4,2,2,4,2,2,4,4,4,2,
    2,6,2,2,3,3,5,2,2,2,2,2,4,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2, 2,6,2,2,3,3,5,2,2,2,2,2,4,4,6,2, 2,5,2,2,2,4,6,2,2,4,2,2,2,4,7,2 };

static inline void nz(V3 *t, uint8_t v) { t->p = (uint8_t)((t->p & ~(FN | FZ)) | (v & 0x80) | (v ? 0 : FZ)); }
static void adc(V3 *t, uint8_t m)
{
    unsigned a = t->a, c = t->p & FC, r = a + m + c;
    if (t->p & FD) {
        unsigned lo = (a & 0x0F) + (m & 0x0F) + c;
        if (lo > 9) r += 6;
        t->p = (uint8_t)((t->p & ~(FV | FN)) | ((~(a ^ m) & (a ^ r) & 0x80) ? FV : 0) | (r & 0x80));
        if (r > 0x99) r += 0x60;
        t->p = (uint8_t)((t->p & ~(FZ | FC)) | ((r & 0xFF) ? 0 : FZ) | (r > 0xFF ? FC : 0));
        t->a = (uint8_t)r;
        return;
    }
    t->p = (uint8_t)((t->p & ~(FV | FC)) | ((~(a ^ m) & (a ^ r) & 0x80) ? FV : 0) | (r > 0xFF ? FC : 0));
    t->a = (uint8_t)r; nz(t, t->a);
}
static void sbc(V3 *t, uint8_t m)
{
    int a = t->a, c = t->p & FC, r = a - m - (1 - c);
    uint8_t v = (((a ^ m) & (a ^ r)) & 0x80) ? FV : 0;
    if (t->p & FD) {
        if ((a & 0x0F) - (m & 0x0F) - (1 - c) < 0) r -= 6;
        if (r < 0) r -= 0x60;
    }
    t->p = (uint8_t)((t->p & ~(FV | FC | FN | FZ)) | v | (r & 0x80) | ((r & 0xFF) ? 0 : FZ) | (a - m - (1 - c) >= 0 ? FC : 0));
    t->a = (uint8_t)r;
}
static inline void cmp(V3 *t, uint8_t r, uint8_t m) { t->p = (uint8_t)((t->p & ~FC) | (r >= m ? FC : 0)); nz(t, (uint8_t)(r - m)); }
static inline uint16_t rd16(V3 *t, uint16_t a) { return (uint16_t)(rd(t, a) | rd(t, (uint16_t)(a + 1)) << 8); }

static uint32_t V3_HOT step(V3 *t)
{
    uint16_t at = t->pc; uint8_t op = rd(t, t->pc++), m; uint16_t ea = 0; uint32_t cy = CYC[op];
#define IMM()  (ea = t->pc++)
#define ZP()   (ea = rd(t, t->pc++))
#define ZPX()  (ea = (uint8_t)(rd(t, t->pc++) + t->x))
#define ZPY()  (ea = (uint8_t)(rd(t, t->pc++) + t->y))
#define ABS()  (ea = rd16(t, t->pc), t->pc += 2)
#define ABX()  (ea = (uint16_t)(rd16(t, t->pc) + t->x), t->pc += 2)
#define ABY()  (ea = (uint16_t)(rd16(t, t->pc) + t->y), t->pc += 2)
#define INX()  (ea = (uint16_t)(rd(t, (uint8_t)(rd(t, t->pc) + t->x)) | rd(t, (uint8_t)(rd(t, t->pc) + t->x + 1)) << 8), t->pc++)
#define INY()  (ea = (uint16_t)((rd(t, rd(t, t->pc)) | rd(t, (uint8_t)(rd(t, t->pc) + 1)) << 8) + t->y), t->pc++)
#define BR(c)  do { int8_t o_ = (int8_t)rd(t, t->pc++); if (c) { t->pc = (uint16_t)(t->pc + o_); cy++; } } while (0)
    switch (op) {
    case 0xA9: IMM(); t->a = rd(t, ea); nz(t, t->a); break; case 0xA5: ZP(); t->a = rd(t, ea); nz(t, t->a); break;
    case 0xB5: ZPX(); t->a = rd(t, ea); nz(t, t->a); break; case 0xAD: ABS(); t->a = rd(t, ea); nz(t, t->a); break;
    case 0xBD: ABX(); t->a = rd(t, ea); nz(t, t->a); break; case 0xB9: ABY(); t->a = rd(t, ea); nz(t, t->a); break;
    case 0xA1: INX(); t->a = rd(t, ea); nz(t, t->a); break; case 0xB1: INY(); t->a = rd(t, ea); nz(t, t->a); break;
    case 0xA2: IMM(); t->x = rd(t, ea); nz(t, t->x); break; case 0xA6: ZP(); t->x = rd(t, ea); nz(t, t->x); break;
    case 0xB6: ZPY(); t->x = rd(t, ea); nz(t, t->x); break; case 0xAE: ABS(); t->x = rd(t, ea); nz(t, t->x); break;
    case 0xBE: ABY(); t->x = rd(t, ea); nz(t, t->x); break;
    case 0xA0: IMM(); t->y = rd(t, ea); nz(t, t->y); break; case 0xA4: ZP(); t->y = rd(t, ea); nz(t, t->y); break;
    case 0xB4: ZPX(); t->y = rd(t, ea); nz(t, t->y); break; case 0xAC: ABS(); t->y = rd(t, ea); nz(t, t->y); break;
    case 0xBC: ABX(); t->y = rd(t, ea); nz(t, t->y); break;
    case 0x85: ZP(); wr(t, ea, t->a); break; case 0x95: ZPX(); wr(t, ea, t->a); break; case 0x8D: ABS(); wr(t, ea, t->a); break;
    case 0x9D: ABX(); wr(t, ea, t->a); break; case 0x99: ABY(); wr(t, ea, t->a); break; case 0x81: INX(); wr(t, ea, t->a); break;
    case 0x91: INY(); wr(t, ea, t->a); break;
    case 0x86: ZP(); wr(t, ea, t->x); break; case 0x96: ZPY(); wr(t, ea, t->x); break; case 0x8E: ABS(); wr(t, ea, t->x); break;
    case 0x84: ZP(); wr(t, ea, t->y); break; case 0x94: ZPX(); wr(t, ea, t->y); break; case 0x8C: ABS(); wr(t, ea, t->y); break;
    case 0xAA: t->x = t->a; nz(t, t->x); break; case 0xA8: t->y = t->a; nz(t, t->y); break;
    case 0x8A: t->a = t->x; nz(t, t->a); break; case 0x98: t->a = t->y; nz(t, t->a); break;
    case 0xBA: t->x = t->s; nz(t, t->x); break; case 0x9A: t->s = t->x; break;
    case 0x48: PUSH(t->a); break; case 0x68: t->a = PULL(); nz(t, t->a); break;
    case 0x08: PUSH(t->p | 0x30); break; case 0x28: t->p = (uint8_t)(PULL() & ~FB); break;
#define GROUP(base, body) \
    case base + 0x09: IMM(); m = rd(t, ea); body; break; case base + 0x05: ZP(); m = rd(t, ea); body; break; \
    case base + 0x15: ZPX(); m = rd(t, ea); body; break; case base + 0x0D: ABS(); m = rd(t, ea); body; break; \
    case base + 0x1D: ABX(); m = rd(t, ea); body; break; case base + 0x19: ABY(); m = rd(t, ea); body; break; \
    case base + 0x01: INX(); m = rd(t, ea); body; break; case base + 0x11: INY(); m = rd(t, ea); body; break;
    GROUP(0x00, (t->a |= m, nz(t, t->a)))
    GROUP(0x20, (t->a &= m, nz(t, t->a)))
    GROUP(0x40, (t->a ^= m, nz(t, t->a)))
    GROUP(0x60, adc(t, m))
    GROUP(0xC0, cmp(t, t->a, m))
    GROUP(0xE0, sbc(t, m))
    case 0xE0: IMM(); cmp(t, t->x, rd(t, ea)); break; case 0xE4: ZP(); cmp(t, t->x, rd(t, ea)); break; case 0xEC: ABS(); cmp(t, t->x, rd(t, ea)); break;
    case 0xC0: IMM(); cmp(t, t->y, rd(t, ea)); break; case 0xC4: ZP(); cmp(t, t->y, rd(t, ea)); break; case 0xCC: ABS(); cmp(t, t->y, rd(t, ea)); break;
    case 0x24: ZP(); m = rd(t, ea); t->p = (uint8_t)((t->p & ~(FN | FV | FZ)) | (m & 0xC0) | ((t->a & m) ? 0 : FZ)); break;
    case 0x2C: ABS(); m = rd(t, ea); t->p = (uint8_t)((t->p & ~(FN | FV | FZ)) | (m & 0xC0) | ((t->a & m) ? 0 : FZ)); break;
#define RMW(base, body) \
    case base + 0x06: ZP(); m = rd(t, ea); body; wr(t, ea, m); break; case base + 0x16: ZPX(); m = rd(t, ea); body; wr(t, ea, m); break; \
    case base + 0x0E: ABS(); m = rd(t, ea); body; wr(t, ea, m); break; case base + 0x1E: ABX(); m = rd(t, ea); body; wr(t, ea, m); break;
    RMW(0x00, (t->p = (uint8_t)((t->p & ~FC) | (m >> 7)), m = (uint8_t)(m << 1), nz(t, m)))
    RMW(0x20, { uint8_t c_ = t->p & FC; t->p = (uint8_t)((t->p & ~FC) | (m >> 7)); m = (uint8_t)(m << 1 | c_); nz(t, m); })
    RMW(0x40, (t->p = (uint8_t)((t->p & ~FC) | (m & 1)), m >>= 1, nz(t, m)))
    RMW(0x60, { uint8_t c_ = t->p & FC; t->p = (uint8_t)((t->p & ~FC) | (m & 1)); m = (uint8_t)(m >> 1 | c_ << 7); nz(t, m); })
    RMW(0xC0, (m--, nz(t, m)))
    RMW(0xE0, (m++, nz(t, m)))
    case 0x0A: t->p = (uint8_t)((t->p & ~FC) | (t->a >> 7)); t->a = (uint8_t)(t->a << 1); nz(t, t->a); break;
    case 0x2A: { uint8_t c_ = t->p & FC; t->p = (uint8_t)((t->p & ~FC) | (t->a >> 7)); t->a = (uint8_t)(t->a << 1 | c_); nz(t, t->a); } break;
    case 0x4A: t->p = (uint8_t)((t->p & ~FC) | (t->a & 1)); t->a >>= 1; nz(t, t->a); break;
    case 0x6A: { uint8_t c_ = t->p & FC; t->p = (uint8_t)((t->p & ~FC) | (t->a & 1)); t->a = (uint8_t)(t->a >> 1 | c_ << 7); nz(t, t->a); } break;
    case 0xCA: t->x--; nz(t, t->x); break; case 0x88: t->y--; nz(t, t->y); break;
    case 0xE8: t->x++; nz(t, t->x); break; case 0xC8: t->y++; nz(t, t->y); break;
    case 0x4C: t->pc = rd16(t, t->pc); break;
    case 0x6C: { uint16_t p_ = rd16(t, t->pc); t->pc = (uint16_t)(rd(t, p_) | rd(t, (uint16_t)((p_ & 0xFF00) | ((p_ + 1) & 0xFF))) << 8); } break;
    case 0x20: { uint16_t d_ = rd16(t, t->pc); t->pc++; PUSH(t->pc >> 8); PUSH(t->pc & 0xFF); t->pc = d_; } break;
    case 0x60: { uint8_t lo_ = PULL(); t->pc = (uint16_t)((lo_ | PULL() << 8) + 1); } break;
    case 0x40: { t->p = (uint8_t)(PULL() & ~FB); uint8_t lo_ = PULL(); t->pc = (uint16_t)(lo_ | PULL() << 8); } break;
    case 0x00: t->pc++; interrupt(t, 0xFFFE, 1); break;
    case 0x10: BR(!(t->p & FN)); break; case 0x30: BR(t->p & FN); break; case 0x50: BR(!(t->p & FV)); break; case 0x70: BR(t->p & FV); break;
    case 0x90: BR(!(t->p & FC)); break; case 0xB0: BR(t->p & FC); break; case 0xD0: BR(!(t->p & FZ)); break; case 0xF0: BR(t->p & FZ); break;
    case 0x18: t->p &= (uint8_t)~FC; break; case 0x38: t->p |= FC; break; case 0x58: t->p &= (uint8_t)~FI; break; case 0x78: t->p |= FI; break;
    case 0xB8: t->p &= (uint8_t)~FV; break; case 0xD8: t->p &= (uint8_t)~FD; break; case 0xF8: t->p |= FD; break; case 0xEA: break;
    default:
        if (!t->crashed) { t->crashed = 1; t->crash_op = op; t->crash_pc = at; }
        break;
    }
    return cy;
}

void V3_HOT v3_run(V3 *t, uint32_t cycles)
{
    const uint64_t end = t->cycles + cycles;
    t->pend = 0;
    t->budget = next_event(t);
    while (t->cycles < end) {
        uint32_t ex;
        if (t->cpu_on) {
            ex = step(t) << t->cpu_div;
            t->instr++;
            t->cycles += ex;
            t->pend += ex;
            if ((t->budget -= (int32_t)ex) <= 0) sync(t);
            if (!(t->p & FI) && (t->ireq & t->int_ctrl)) interrupt(t, 0xFFFE, 0);
        } else {
            if (t->pend) sync(t);
            /* asleep: jump straight to the next 32768 Hz edge of the time base, then check the wake-up flags */
            ex = (uint32_t)((t->t1khz_cnt + 127) / 128);
            if (ex < 1) ex = 1;
            if (t->cycles + ex > end) ex = (uint32_t)(end - t->cycles);
            if (!ex) break;
            t->cycles += ex;
            if (t->clk32k) timers(t, ex);
            if (t->wake_ctrl & t->wakereq) { t->cpu_on = 1; t->cpu_div = 2; }
            t->budget = next_event(t);
        }
    }
    if (t->pend) sync(t);   /* between runs the state is whole (saves, the screen) */
}
void v3_set_fixed_copy(V3 *t, const uint8_t *copy16k) { t->fixed = copy16k ? copy16k : t->rom + 0x4000; }

void v3_reset(V3 *t)
{
    uint8_t ee[1024]; memcpy(ee, t->eeprom, sizeof ee);
    const uint8_t *rom = t->rom; void (*tone)(V3 *, int, uint32_t, uint8_t) = t->on_tone; void *user = t->user; const uint8_t *fixed = t->fixed;
    memset(t, 0, sizeof *t);
    memcpy(t->eeprom, ee, sizeof ee);
    t->rom = rom; t->on_tone = tone; t->user = user; t->fixed = fixed ? fixed : rom + 0x4000;
    t->cpu_div = 2; t->cpu_on = 1; t->clk32k = 0x80;
    t->ee.scl = 1; t->ee.sda = 1;
    t->s = 0xFD; t->p = 0x24;
    t->pc = rd16(t, 0xFFFC);
}
void v3_init(V3 *t, const uint8_t *rom)
{
    memset(t, 0, sizeof *t);
    t->rom = rom;
    v3_reset(t);
}
void v3_set_keys(V3 *t, uint8_t keys)
{
    uint8_t before = port_read(t, PA);
    t->keys = keys & 7;
    if (port_read(t, PA) & ~before & 7) t->wakereq |= 0x01;   /* pin_handler: a key going down is an external wake-up */
}
int v3_sleeping(const V3 *t) { return !t->cpu_on; }

int v3_looks_like_rom(const uint8_t *head, const uint8_t *vec, uint32_t size)
{
    (void)head;
    if (size != V3_ROM_SIZE) return 0;
    /* vectors of the US/EU dump: NMI E247, RESET C800, IRQ E20B */
    return vec[0] == 0x47 && vec[1] == 0xE2 && vec[2] == 0x00 && vec[3] == 0xC8 && vec[4] == 0x0B && vec[5] == 0xE2;
}

static int lcd_on(const V3 *t) { return t->clk32k && ((t->lcd_ctrl1 & 0x0D) == 0x01 || (t->lcd_ctrl1 & 0x04)); }
static int lcd_bit(const V3 *t, int b, int k)
{
    if (!t->clk32k) return 0;
    if ((t->lcd_ctrl1 & 0x0D) == 0x01) return (t->lcd[b] >> k) & 1;
    return (t->lcd_ctrl1 & 0x04) != 0;
}
void v3_render(const V3 *t, uint8_t *px)
{
    memset(px, 0, V3_LCD_W * V3_LCD_H);
    if (!lcd_on(t)) return;
    /* Tamagotchi_v3.svg: memory row r (16 bytes). Bytes 0-3 (bit 0 = left): rows 1-7 are screen rows 0-6, rows 15..8 screen rows 7-14.
     * Bytes 4-7 run right to left: rows 8-15 are screen rows 15-22, rows 7..1 screen rows 23-29. Row 0 holds the icons. */
    for (int r = 1; r < 16; r++)
        for (int c = 0; c < 8; c++) {
            int y = c < 4 ? (r < 8 ? r - 1 : 22 - r) : (r >= 8 ? r + 7 : 30 - r);
            for (int k = 0; k < 8; k++) {
                int x = c < 4 ? c * 8 + k : 31 - ((c - 4) * 8 + k);
                if (lcd_bit(t, r * 16 + c, k)) px[y * V3_LCD_W + x] = 3;
            }
        }
}
void v3_icons(const V3 *t, uint8_t *ic)
{
    static const uint8_t at[V3_ICONS][2] = { {0,7},{1,0},{1,1},{1,2},{1,3}, {6,3},{6,2},{6,1},{6,0},{5,7} };
    for (int i = 0; i < V3_ICONS; i++) ic[i] = lcd_bit(t, at[i][0], at[i][1]) ? 3 : 0;
}

#define V3_STATE_MAGIC 0x31305633u   /* "3V01" */
#define V3_SAVED_SIZE  ((offsetof(V3, rom) + 7u) & ~7u)
uint32_t v3_state_size(void) { return 8 + (uint32_t)V3_SAVED_SIZE; }
void v3_state_save(const V3 *t, uint8_t *out)
{
    uint32_t magic = V3_STATE_MAGIC, size = (uint32_t)V3_SAVED_SIZE;
    memcpy(out, &magic, 4); memcpy(out + 4, &size, 4);
    memset(out + 8, 0, V3_SAVED_SIZE);
    memcpy(out + 8, t, offsetof(V3, rom));
}
int v3_state_load(V3 *t, const uint8_t *in, uint32_t n)
{
    uint32_t magic, size;
    if (n < 8) return 0;
    memcpy(&magic, in, 4); memcpy(&size, in + 4, 4);
    if (magic != V3_STATE_MAGIC || size != V3_SAVED_SIZE || n < 8 + size) return 0;
    memcpy(t, in + 8, offsetof(V3, rom));
    return 1;
}
