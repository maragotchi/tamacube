#include "../emu.h"
#include <stdlib.h>

#define CMU_BASE 0x301B00u
#define IOB(a) e->ioram[(a) - e->dev.io_base]

/* Profiles locate the IR block; the byte pipe remains at 0x301700. */
#define IR_BASE   (e->dev.ir_base)
#define IR_DATA0  (IR_BASE + 0u)
#define IR_RXDATA (IR_BASE + 1u)   /* reading clears IR_STAT bit 0 */
#define IR_STAT   (IR_BASE + 2u)   /* bit 0 RX ready; bits 2-4 errors; bit 5 TX busy */
#define IR_CTL    (IR_BASE + 3u)
#define IR_MODE   (IR_BASE + 4u)
#define IR_TRIG   (IR_BASE + 5u)
#define IR_BAUD_LO (IR_BASE + 6u)  /* baud divisor low = clock/baud - 1 */
#define IR_BAUD_HI (IR_BASE + 7u)
#define IR_LAST    (IR_BASE + 7u)
#define SIO_RX   0x301700u    /* receive data */
#define SIO_TX   0x301704u    /* transmit data */
#define SIO_CTL  0x301708u    /* control (0x1F02 config; bit0 enable) */
#define SIO_STAT 0x301714u    /* status; bit 0x40 = busy */

static void ir_tx_byte(Emu *e, uint8_t byte);
/* The Tamagotchi m!x's chip, the S1C33L27 (l27.h, included at the end of this file): every I/O access goes there while e->l27.on. */
static uint8_t l27_read8(Emu *e, uint32_t a);
static void l27_write8(Emu *e, uint32_t a, uint8_t v);
static uint32_t l27_read32(Emu *e, uint32_t a);
static void l27_write32(Emu *e, uint32_t a, uint32_t v);
static void l27_buttons(Emu *e, uint8_t mask);
static void l27_tick(Emu *e, uint32_t cycles);
static uint32_t l27_halt_cycles(Emu *e, uint32_t tick, uint32_t since);

/* A Deco Pierce plugged into a P's. The game reads a pierce as a serial flash chip on the byte pipe; chip select is 0x30038C bit 4,
 * low = selected (the game's routines at 0x025212E6 / 0x025212F0). It reads with 03 + three address bytes, 256 bytes at a time, the
 * whole chip when it links one, and then puts its own mark into the pierce's first sector: 06, 20 (sector erase) + address, 06,
 * 02 (program) + address + data, asking 05 (status: bit 1 = writing allowed) in between. Each visit starts with 9F (the chip's ID),
 * sent before the port is switched on and with the select line still low from the last visit's end; the ID has to come back the
 * same when it links as when it first looked, or the link fails. The ID here is the one the PC test linked with. The P's infrared
 * links never send on this port (PC runs, 9 December), so with a pierce in, every byte sent while selected is the pierce's. The
 * contents are the app's buffer; the mark goes into that buffer and nowhere else. Kept out of Emu: a saved state must not carry the
 * pointer, and Emu's size is what tells saved states apart. */
#define PIERCE_SELECT 0x30038Cu
static const uint8_t PIERCE_ID[3] = {0xBF, 0x25, 0x8C};
uint8_t *periph_pierce; uint32_t periph_pierce_len, periph_pierce_reads;
static uint32_t pierce_addr; static uint16_t pierce_n; static uint8_t pierce_sel, pierce_cmd, pierce_wel;

void periph_pierce_plug(Emu *e, uint8_t *image, uint32_t len)
{
    periph_pierce = image; periph_pierce_len = image ? len : 0; periph_pierce_reads = 0;
    pierce_n = 0; pierce_cmd = 0; pierce_wel = 0;
    pierce_sel = !(IOB(PIERCE_SELECT) & 0x10);   /* the line as the game left it */
}

static __attribute__((noinline)) void pierce_select(uint8_t v)
{
    const uint8_t sel = !(v & 0x10);
    if (sel && !pierce_sel) pierce_n = 0;                                                    /* a new command */
    if (!sel && pierce_sel && (pierce_cmd == 0x02 || pierce_cmd == 0x20)) pierce_wel = 0;    /* a write ends its permission */
    pierce_sel = sel;
}

static __attribute__((noinline)) uint8_t pierce_byte(uint8_t out)
{
    const uint16_t n = pierce_n; if (pierce_n < 0xFFFF) pierce_n++;
    if (n == 0) { pierce_cmd = out; pierce_addr = 0; if (out == 0x06) pierce_wel = 1; else if (out == 0x04) pierce_wel = 0; return 0xFF; }
    if (pierce_cmd == 0x05) return pierce_wel ? 0x02 : 0x00;
    if (pierce_cmd == 0x9F) return n <= 3 ? PIERCE_ID[n - 1] : 0xFF;
    if (pierce_cmd != 0x03 && pierce_cmd != 0x02 && pierce_cmd != 0x20) return 0xFF;
    if (n <= 3) {
        pierce_addr = (pierce_addr << 8) | out;
        if (n == 3 && pierce_cmd == 0x20 && pierce_wel && pierce_addr < periph_pierce_len) {
            const uint32_t from = pierce_addr & ~0xFFFu, left = periph_pierce_len - from;
            memset(periph_pierce + from, 0xFF, left < 0x1000u ? left : 0x1000u);
        }
        return 0xFF;
    }
    uint8_t in = 0xFF;
    if (pierce_cmd == 0x03) { if (pierce_addr < periph_pierce_len) in = periph_pierce[pierce_addr]; periph_pierce_reads++; }
    else if (pierce_cmd == 0x02 && pierce_wel && pierce_addr < periph_pierce_len) periph_pierce[pierce_addr] &= out;
    pierce_addr++;
    return in;
}

static void watch_read(Emu *e, uint32_t a, int size);
static void watch_write(Emu *e, uint32_t a, uint32_t v, int size);

static uint32_t IRAM_ATTR ioram_r32(Emu *e, uint32_t a)
{
    uint8_t *p = e->ioram + (a - e->dev.io_base);
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void IRAM_ATTR ioram_w32(Emu *e, uint32_t a, uint32_t v)
{
    uint8_t *p = e->ioram + (a - e->dev.io_base);
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void IRAM_ATTR cmu_recalc(Emu *e)
{
    Cmu *c = &e->cmu;
    uint32_t oscsel  = (c->sccr >> 2) & 3;
    uint32_t osc3div = (c->sccr >> 8) & 7;
    uint32_t mclkdiv = (c->sccr >> 12) & 1;
    uint32_t pllindiv = (c->sccr >> 20) & 0xF;
    uint32_t pllpowr = c->pllc & 1;
    uint32_t plln    = (c->pllc >> 4) & 0xF;
    double f;
    const char *src;
    if (oscsel == 1) { f = 32768.0; src = "OSC1"; }
    else if (oscsel == 3 && pllpowr) {
        f = c->osc3_hz / (double)(pllindiv + 1) * (double)(plln + 1);
        src = "PLL";
    } else {
        f = c->osc3_hz / (double)(1u << osc3div);
        src = "OSC3";
    }
    if (mclkdiv) f /= 2.0;
    if (f != c->mclk_hz) {
        static int logged;
        c->mclk_hz = f;
        if (e->core_id == 0 && (logged < 16 || e->io_log)) {
            fprintf(stderr, "[cmu] MCLK = %.4f MHz (src=%s sccr=%08x pllc=%08x, OSC3=%.4f MHz) pc=%08x\n",
                    f / 1e6, src, c->sccr, c->pllc, c->osc3_hz / 1e6, e->pc);
            if (++logged == 16)
                fprintf(stderr, "[cmu] (further MCLK toggles suppressed; use --io-log to keep them)\n");
        }
    }
}

static void IRAM_ATTR cmu_write32(Emu *e, uint32_t a, uint32_t v)
{
    Cmu *c = &e->cmu;
    uint32_t off = a - CMU_BASE;
    if (off == 0x24) { c->unlocked = ((v & 0xFF) == 0x96); ioram_w32(e, a, v); return; }
    if (off <= 0x14 && !c->unlocked) {
        fprintf(stderr, "[cmu] write %08x=%08x BLOCKED (protected) pc=%08x\n", a, v, e->pc);
        return;
    }
    ioram_w32(e, a, v);
    switch (off) {
    case 0x08: c->sccr = v; cmu_recalc(e); break;
    case 0x0C: c->pllc = v; cmu_recalc(e); break;
    case 0x14: c->opt = v; break;
    default: break;
    }
}

void IRAM_ATTR periph_write32(Emu *e, uint32_t a, uint32_t v)
{
    if (e->l27.on) { l27_write32(e, a, v); return; }
    if (e->watch_hi) watch_write(e, a, v, 4);
    mem_io_log_touch(e, a, 1, v, 4);
    if (e->ir_log && a >= 0x301700u && a <= 0x30171Fu)
        fprintf(stderr, "[ir%c] wr32 %08x = %08x pc=%08x\n",
                e->core_id ? 'B' : 'A', a, v, e->pc);
    if (a == SIO_TX && periph_pierce && pierce_sel) {   /* to the pierce; its answer is there at once */
        ioram_w32(e, a, v);
        ioram_w32(e, SIO_RX, pierce_byte((uint8_t)v));
        return;
    }
    if (a == SIO_TX) {
        ioram_w32(e, a, v);
        ir_tx_byte(e, (uint8_t)v);
        return;
    }
    if (a - CMU_BASE <= 0x24) { cmu_write32(e, a, v); return; }
    if (a == 0x301900) {                       /* RTC int status: write 1 to clear */
        if (v & 1) { IOB(0x301900) &= (uint8_t)~1u; e->rtcirq_clears++; }
        return;
    }
    ioram_w32(e, a, v);
}

uint32_t IRAM_ATTR periph_read32(Emu *e, uint32_t a)
{
    if (e->l27.on) return l27_read32(e, a);
    if (e->watch_hi) watch_read(e, a, 4);
    /* Never report serial busy; firmware waits synchronously for it to clear. */
    if (a == SIO_STAT) {
        uint32_t s = ioram_r32(e, a) & ~0x40u;
        if (e->ir_log) {
            static uint32_t seen[32]; static int n;
            int k = 0; for (; k < n; k++) if (seen[k] == e->pc) break;
            if (k == n && n < 32) { seen[n++] = e->pc;
                fprintf(stderr, "[ir%c] rd SIO_STAT -> %08x pc=%08x\n",
                        e->core_id ? 'B' : 'A', s, e->pc); }
        }
        mem_io_log_touch(e, a, 0, s, 4);
        return s;
    }
    if (a == SIO_RX) {                 /* reading consumes the received byte */
        uint32_t b = ioram_r32(e, a);
        IOB(IR_STAT) &= (uint8_t)~0x01u;
        mem_io_log_touch(e, a, 0, b, 4);
        return b;
    }
    uint32_t v = ioram_r32(e, a);
    mem_io_log_touch(e, a, 0, v, 4);
    return v;
}

static void itc_scan(Emu *e);

/* T0 is audible when running, PTM is on, its clock is enabled, and 0 < CRA < CRB. */
static void IRAM_ATTR tone_update(Emu *e)
{
    static const uint32_t pd[8] = {1,2,4,16,64,256,1024,4096};
    uint16_t cra = (uint16_t)(IOB(0x300780) | (IOB(0x300781) << 8));
    uint16_t crb = (uint16_t)(IOB(0x300782) | (IOB(0x300783) << 8));
    uint8_t  ctl = IOB(0x300786), ck = IOB(0x3007E0);
    uint8_t on = (ctl & 1) && (ctl & 4) && (ck & 8) && cra > 0 && cra < crb;
    double mhz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
    float freq = (float)(mhz / pd[ck & 7] / (double)(crb + 1));
    if (on == e->tone_on && (!on || freq == e->tone_freq)) return;
    e->tone_on = on; e->tone_freq = freq;
    struct ToneEv *ev = &e->tone_ev[e->tone_ev_w % TONE_EV_N];
    ev->cyc = e->cycles; ev->t = e->emu_secs + (double)(e->cycles - e->last_tick) / mhz; ev->freq = freq; ev->on = on;
    ev->duty = (float)cra / (float)(crb + 1);
    e->tone_ev_w++;
    if (e->tone_log)
        fprintf(stderr, "[tone] %10.2fms => %s %.1fHz\n",
                e->cycles * 1000.0 / mhz, on ? "ON " : "off", freq);
}

/* IR registers: B10 TX, B11 RX, B12 status, B14 mode, B15 RX enable,
 * and B16/B17 baud divisor. ITC bits 3/4/5 map to vectors 60/61/62. */

/* 8N1 byte time. IR uses a fixed 576 kHz divisor clock; NFC uses MCLK/16. */
static uint64_t IRAM_ATTR ir_byte_cycles(Emu *e)
{
    uint32_t div = (uint32_t)IOB(IR_BAUD_LO) | ((uint32_t)(IOB(IR_BAUD_HI) & 0xF) << 16);
    double mclk = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
    double base = e->dev.nfc_pn512 ? mclk / 16.0 : 576000.0;
    double baud = base / (double)(div + 1);
    if (!(baud >= 300.0 && baud <= 1000000.0)) baud = 115200.0;
    double c = mclk * 10.0 / baud;
    return (uint64_t)(c > 1.0 ? c : 1.0);
}

static void ir_raise(Emu *e, int bit)      /* ITC bit maps to vector 57 + bit */
{
    IOB(0x300286) |= (uint8_t)(1u << bit);
    itc_scan(e);
}

/* NFC always uses TX-done bit 5. IR uses whichever TX line is enabled. */
static void IRAM_ATTR ir_tx_done_raise(Emu *e)
{
    if (e->dev.nfc_pn512) { ir_raise(e, 5); return; }
    uint8_t en = IOB(0x300276);
    if (en & 0x20)      ir_raise(e, 5);
    else if (en & 0x08) ir_raise(e, 3);
    else if (en & 0x10) ir_raise(e, 4);
}

/* B15 pauses PN512 replies; unread data holds the next reply back. */
static void IRAM_ATTR nfc_pump(Emu *e)
{
    Pn512 *n = &e->nfc;
    if (n->txq_r == n->txq_w) return;
    if (!IOB(IR_TRIG)) return;
    if (IOB(IR_STAT) & 0x01u) {
        if (e->cycles < n->reply_at + 64 * ir_byte_cycles(e)) return;
        e->ir_overruns++;
    }
    IOB(IR_RXDATA) = n->txq[n->txq_r++ % PN512_TXQ_N];
    IOB(IR_STAT) |= 0x01u;
    n->reply_at = e->cycles;               /* starts the overrun window */
    ir_raise(e, 4);                        /* RX interrupt */
}

/* Silent ring of UART IR bytes for link debugging (serial 'I'): k 0 = sent, 1 = delivered to the game, 2 = arrived while the receiver was off (dropped), 3 = IR_TRIG armed */
struct IrbEv { double t; uint8_t k, b, pad[2]; uint32_t w; };
#ifdef ESP_PLATFORM
#define IRB_STATIC 16u                                /* the app swaps in a big one from the PSRAM; 8 KB inside the chip were only in the way */
#else
#define IRB_STATIC 512u
#endif
static struct IrbEv irb_static[IRB_STATIC]; struct IrbEv *irb = irb_static; unsigned irb_mask = IRB_STATIC - 1, irb_n;
double ir_data_emu = -100.0;                          /* emulated time of the last data-phase frame header (c0 04 / c0 05) seen in either direction: the sketch relaxes the link timing for it */
static inline void irb_put(Emu *e, uint8_t k, uint8_t b)
{
    static uint8_t prev_b;
    if (k <= 1) { if (prev_b == 0xC0 && (b == 0x04 || b == 0x05)) ir_data_emu = e->emu_secs; prev_b = b; }
    double hz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
    struct IrbEv *v = &irb[irb_n++ & irb_mask];
    v->t = e->emu_secs + (double)(e->cycles - e->last_tick) / hz; v->k = k; v->b = b; v->w = (uint32_t)(link_now_us() / 1000);
}

static void IRAM_ATTR ir_tx_byte(Emu *e, uint8_t byte)
{
    e->ir_tx_symbols++; irb_put(e, 0, byte);
    /* Log emulated and host time so separate processes can be aligned. */
    if (e->ir_log)
        fprintf(stderr, "[ir%c] TX#%llu byte=%02x ctl=%02x pc=%08x t=%.6f h=%llu\n",
                e->core_id ? 'B' : 'A', (unsigned long long)e->ir_tx_symbols,
                byte, IOB(IR_CTL), e->pc, e->emu_secs,
                (unsigned long long)link_now_us());
    if (e->dev.nfc_pn512) {
        /* PN512 replies return through nfc_pump, not the peer link. */
        pn512_host_byte(e, byte);
    } else if (e->link) {
        /* Wire duration comes from the firmware's baud divisor. */
        double mclk = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
        link_set_tx_byte_us(e->link, (unsigned)(ir_byte_cycles(e) * 1000000.0 / mclk));
        link_tx(e->link, e->core_id, byte);
    }
    /* Clear TX busy before raising TX done. */
    IOB(IR_STAT) &= (uint8_t)~0x20u;
    if (!e->ir_fast) {
        /* TX remains unready until the byte completes. */
        e->ir_tx_ready_at = e->cycles + ir_byte_cycles(e);
        return;
    }
    ir_tx_done_raise(e);
}

/* Receiver startup takes one byte-time. */
void IRAM_ATTR periph_ir_session_begin(Emu *e)
{
    e->ir_rx_next_at = e->cycles + ir_byte_cycles(e);
}

/* Read RAM without I/O side effects; invalid addresses return zero. */
static uint8_t IRAM_ATTR ram_peek8(Emu *e, uint32_t a)
{
    const DeviceProfile *d = &e->dev;
    if (a - d->a0ram_base  < d->a0ram_size)  return e->a0ram[a - d->a0ram_base];
    if (a - d->ivram_base  < d->ivram_size)  return e->ivram[a - d->ivram_base];
    if (a - d->dstram_base < d->dstram_size) return e->dstram[a - d->dstram_base];
    return 0;
}

/* Session state may be an absolute byte or a byte reached through a context pointer. */
uint8_t IRAM_ATTR periph_ir_session_state(Emu *e)
{
    const DeviceProfile *d = &e->dev;
    if (d->ir_mode_flag)
        return ram_peek8(e, d->ir_mode_flag);
    if (!d->ir_ctx_ptr) return 0;
    uint32_t p = d->ir_ctx_ptr;
    uint32_t ctx = (uint32_t)ram_peek8(e, p)            |
                   (uint32_t)ram_peek8(e, p + 1) <<  8  |
                   (uint32_t)ram_peek8(e, p + 2) << 16  |
                   (uint32_t)ram_peek8(e, p + 3) << 24;
    /* Reject stale context pointers unless they land in mapped RAM. */
    if (!ctx) return 0;
    if (ctx - d->a0ram_base  >= d->a0ram_size &&
        ctx - d->ivram_base  >= d->ivram_size &&
        ctx - d->dstram_base >= d->dstram_size) return 0;
    return ram_peek8(e, ctx + IR_CTX_STATE);
}

/* iD and iD L must receive peer traffic before entering a session. */
static int IRAM_ATTR ir_rx_gated_on_session(Emu *e)
{
    return e->dev.ir_mode_flag != 0;
}

static void IRAM_ATTR ir_rx_poll(Emu *e)
{
    /* Unarmed receivers lose bytes. Some profiles also gate on session state. */
    if ((ir_rx_gated_on_session(e) && !periph_ir_session_state(e)) || !IOB(IR_TRIG)) {
        while (e->link && link_rx_pending(e->link, e->core_id)) {
            irb_put(e, 2, (uint8_t)link_rx(e->link, e->core_id));
            e->ir_rx_dropped_idle++;
            /* Discarded traffic may still raise the peer-detect interrupt. */
            if (periph_ir_session_state(e) != 1) {
                IOB(0x300287) |= 0x08u;      /* flag latches even if masked */
                itc_scan(e);
            }
        }
        return;
    }
    if (!e->ir_fast && e->cycles < e->ir_rx_next_at) return;
    /* Hold unread data briefly, then allow a hardware-style overrun. */
    if (IOB(IR_STAT) & 0x01u) {
        if (e->cycles < e->ir_rx_next_at + 64 * ir_byte_cycles(e)) return;
        e->ir_overruns++;
    }
    if (!e->link || !link_rx_pending(e->link, e->core_id)) return;
    int b = link_rx(e->link, e->core_id);
    if (b < 0) return;
    e->ir_rx_symbols++; irb_put(e, 1, (uint8_t)b);
    /* Each queued byte is another byte-time of receiver backlog. */
    if (e->ir_log) {
        int qi = (e->link && !e->link->net) ? e->core_id : 0;
        fprintf(stderr, "[ir%c] RX#%llu byte=%02x t=%.6f h=%llu q=%u\n",
                e->core_id ? 'B' : 'A', (unsigned long long)e->ir_rx_symbols, (unsigned)b,
                e->emu_secs, (unsigned long long)link_now_us(),
                e->link ? e->link->tail[qi] - e->link->head[qi] : 0u);
    }
    IOB(SIO_RX)    = (uint8_t)b;
    IOB(IR_RXDATA) = (uint8_t)b;
    /* Set RX ready only; bits 2-4 report errors. */
    IOB(IR_STAT) |= 0x01u;
    /* Pace UART delivery at one byte-time. GPIO IR has its own clock. */
    e->ir_rx_next_at = e->cycles + ir_byte_cycles(e);
    /* UART flags latch while their interrupts are masked. */
    ir_raise(e, 4);
}

/* The A/D converter: it measures the battery. The games start a conversion and halt until its interrupt has come. One takes 20 clocks of the
 * converter, each 256 of the CPU's (300520). They used to be done at once, before the halt, and a 4U that had switched everything else off was
 * never woken again: after a link nobody answered it stood on LINK FAILED for good (25 December). What is left of a conversion is counted in
 * l27.adc_acc, which only the m!x uses otherwise (Emu keeps its size: that is what tells saved states apart). */
#define ADC_CYCLES 5120u

static void IRAM_ATTR adc_tick(Emu *e, uint32_t cycles)
{
    if (e->l27.adc_acc > cycles) { e->l27.adc_acc -= cycles; return; }
    e->l27.adc_acc = 0;
    IOB(0x300540) = 0x50; IOB(0x300541) = 0x03;       /* a healthy battery; the games call 0x2E3 and less a low one */
    IOB(0x300548) = 0x50; IOB(0x300549) = 0x03;
    IOB(0x300287) |= 2;
}

/* Cycles until the conversion that runs is done, `cap` when none does. */
static uint64_t IRAM_ATTR adc_until_done(const Emu *e, uint64_t cap)
{
    if (!e->l27.adc_acc || e->l27.on) return cap;
    const uint64_t since = e->cycles - e->last_tick, left = e->l27.adc_acc > since ? e->l27.adc_acc - since : 1;
    return left < cap ? left : cap;
}

void IRAM_ATTR periph_write8(Emu *e, uint32_t a, uint8_t v)
{
    if (e->l27.on) { l27_write8(e, a, v); return; }
    if (e->watch_hi) watch_write(e, a, v, 1);
    mem_io_log_touch(e, a, 1, v, 1);
    if (a == PIERCE_SELECT && periph_pierce) pierce_select(v);   /* the plugged-in pierce's chip select; the write itself goes on as ever */
    if (a - CMU_BASE <= 0x27) {   /* merge byte writes into the 32-bit CMU model */
        uint32_t word = a & ~3u;
        uint32_t cur = ioram_r32(e, word);
        int sh = (a & 3) * 8;
        cmu_write32(e, word, (cur & ~(0xFFu << sh)) | ((uint32_t)v << sh));
        return;
    }
    if (a >= 0x300280 && a <= 0x30028F) {         /* ITC cause flags: write-1-to-clear */
        e->ioram[a - e->dev.io_base] &= (uint8_t)~v;
        itc_scan(e);
        return;
    }
    if (a == 0x3002A9) {                          /* PN512 IRQ-pin flag: write-1-to-clear */
        e->ioram[a - e->dev.io_base] &= (uint8_t)~v;
        itc_scan(e);
        return;
    }
    if (a == 0x301900) {                          /* RTC int status: write 1 to clear */
        if (v & 1) { e->ioram[a - e->dev.io_base] &= (uint8_t)~1u; e->rtcirq_clears++; }
        return;
    }
    if (a == 0x300544) e->l27.adc_acc = (v & 0x06) == 0x06 ? ADC_CYCLES : 0;   /* A/D converter: bit 2 on, bit 1 start; its ISR clears both */
    /* GPIO-IR sends one mark per burst of TX-bit carrier edges. */
    if (e->dev.ir_gpio && a == 0x300380) {
        uint8_t old = e->irg_port_latch;
        e->irg_port_latch = v;
        e->ioram[a - e->dev.io_base] = v;
        if ((old ^ v) & (uint8_t)(1u << e->dev.ir_gpio_tx_bit)) {
            if (!e->irg_tx_burst) {
                e->irg_tx_burst = 1;
                e->irg_tx_start = e->cycles;
                e->ir_active_at = e->emu_secs;
            }
            e->irg_tx_last_edge = e->cycles;
        }
        return;
    }
    if (a >= IR_BASE && a <= IR_LAST) {
        uint8_t old_trig = IOB(IR_TRIG);
        e->ir_active_at = e->emu_secs;
        uint8_t old = e->ioram[a - e->dev.io_base];
        e->ioram[a - e->dev.io_base] = v;
        if (e->ir_log && a != IR_BAUD_LO && a != IR_BAUD_HI)
            fprintf(stderr, "[ir%c] wr %08x = %02x pc=%08x\n",
                    e->core_id ? 'B' : 'A', a, v, e->pc);
        /* B13's top bits gate the carrier. */
        if (a == IR_CTL) {
            int on_now = (v & 0xC0) != 0, on_before = (old & 0xC0) != 0;
            if (on_now != on_before) {
                double hz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
                uint64_t d = e->ir_edges ? e->cycles - e->ir_last_edge_cyc : 0;
                e->ir_edges++;
                if (e->ir_log)
                    fprintf(stderr, "[ir%c] CARRIER %s after %9.1fus (%llu cyc) pc=%08x\n",
                            e->core_id ? 'B' : 'A', on_now ? "ON " : "OFF",
                            d * 1e6 / hz, (unsigned long long)d, e->pc);
                e->ir_last_edge_cyc = e->cycles;
            }
        }
        if (a == IR_DATA0) ir_tx_byte(e, v);
        /* Arming the receiver restarts its one-byte initialization delay. */
        if (a == IR_TRIG && v != old_trig) irb_put(e, 3, v);
        if (a == IR_TRIG && v && !old_trig) periph_ir_session_begin(e);
        if (e->ir_log && (a == IR_BAUD_LO || a == IR_BAUD_HI)) {
            uint32_t div = (uint32_t)IOB(IR_BAUD_LO) | ((uint32_t)(IOB(IR_BAUD_HI) & 0xF) << 16);
            fprintf(stderr, "[ir%c] baud divisor = %u (=> %.0f baud @576k, %.0f @1.152M)\n",
                    e->core_id ? 'B' : 'A', div,
                    576000.0 / (div + 1), 1152000.0 / (div + 1));
        }
        return;
    }
    if (e->tone_log && ((a >= 0x300780 && a <= 0x3007AF) ||
                        (a >= 0x3007E0 && a <= 0x3007EB) || a == 0x3007DC)) {
        static const char *rn[8] = {"CRA.l","CRA.h","CRB.l","CRB.h","TC.l","TC.h","CTL","x7"};
        double ms = e->cmu.mclk_hz > 0 ? e->cycles * 1000.0 / e->cmu.mclk_hz : 0;
        char nm[16];
        if (a == 0x3007DC) snprintf(nm, sizeof nm, "PAUSE");
        else if (a >= 0x3007E0) snprintf(nm, sizeof nm, "T%u.clkctl", (unsigned)(a - 0x3007E0) / 2);
        else snprintf(nm, sizeof nm, "T%u.%s", (unsigned)(a - 0x300780) / 8, rn[(a - 0x300780) % 8]);
        fprintf(stderr, "[tone] %10.2fms %-10s(%08x) = %02x pc=%08x\n", ms, nm, a, v, e->pc);
    }
    /* Restarting T2 emits one decaying note even if firmware leaves the timer on. */
    if (a == 0x3007E4 && (v & 8)) {
        static const uint32_t pd[8] = {1,2,4,16,64,256,1024,4096};
        double mhz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
        uint16_t cra = (uint16_t)(IOB(0x300790) | (IOB(0x300791) << 8));
        uint16_t crb = (uint16_t)(IOB(0x300792) | (IOB(0x300793) << 8));
        if (crb > 1) {
            e->t2_freq = mhz / pd[v & 7] / (double)(crb + 1);
            e->t2_duty = (cra > 0 && cra < crb) ? (double)cra / (double)(crb + 1) : 0.5;
            e->t2_attacks++;
        }
    }
    if (a >= 0x300780 && a <= 0x3007AF) {
        int x = (int)((a - 0x300780) / 8);
        int off = (int)((a - 0x300780) % 8);
        if (off == 6) {
            if (v & 2) { e->t16[x].counter = 0; e->t16[x].accum = 0; }
            e->ioram[a - e->dev.io_base] = v & (uint8_t)~2u; /* PRSET self-clears */
            if (x == 0) tone_update(e);
            return;
        }
        if (off == 4) {
            e->t16[x].counter = (uint16_t)((e->t16[x].counter & 0xFF00) | v);
            e->t16[x].a_fired = 0;
            e->ioram[a - e->dev.io_base] = v;
            return;
        }
        if (off == 5) {
            e->t16[x].counter = (uint16_t)((e->t16[x].counter & 0x00FF) | ((uint16_t)v << 8));
            e->ioram[a - e->dev.io_base] = v;
            return;
        }
    }
    e->ioram[a - e->dev.io_base] = v;
    if ((a >= 0x300270 && a <= 0x30027F) || a == 0x3002A6) itc_scan(e);
    if ((a >= 0x300780 && a <= 0x300783) || a == 0x3007E0) tone_update(e);
}

static void IRAM_ATTR watch_read(Emu *e, uint32_t a, int size)
{
    if (e->core_id != 0) return;   /* only core A logs watch hits */
    static uint64_t seen[WATCH_SEEN(512)];
    static int n;
    if (a < e->watch_lo || a >= e->watch_hi) return;
    uint64_t key = ((uint64_t)e->pc << 32) | a;
    for (int i = 0; i < n; i++) if (seen[i] == key) return;
    if (n < WATCH_SEEN(512)) seen[n++] = key;
    fprintf(stderr, "[watch] read%d %08x at pc=%08x cyc=%llu\n",
            size, a, e->pc, (unsigned long long)e->cycles);
}

static void IRAM_ATTR watch_write(Emu *e, uint32_t a, uint32_t v, int size)
{
    if (e->core_id != 0) return;   /* only core A logs watch hits */
    static uint64_t seen[WATCH_SEEN(1024)];
    static int n;
    if (a < e->watch_lo || a >= e->watch_hi) return;
    uint64_t key = ((uint64_t)e->pc << 40) | ((uint64_t)(a & 0xFFFFF) << 20) | (v & 0xFFFFF);
    for (int i = 0; i < n; i++) if (seen[i] == key) return;
    if (n < WATCH_SEEN(1024)) seen[n++] = key;
    fprintf(stderr, "[watch] WRITE%d %08x = %x at pc=%08x cyc=%llu\n",
            size, a, v, e->pc, (unsigned long long)e->cycles);
}

uint8_t IRAM_ATTR periph_read8(Emu *e, uint32_t a)
{
    if (e->l27.on) return l27_read8(e, a);
    if (e->watch_hi) watch_read(e, a, 1);
    /* P00-P02 are active-low buttons; P06 polarity is profile-specific. */
    if (a == 0x300380) {
        uint8_t p06 = (e->debug_strap == e->dev.debug_strap_high) ? 0x40 : 0x00;
        uint8_t v = (uint8_t)((0x07u | p06) & ~(e->btn_mask & 7));
        /* The GPIO IR demodulator idles high and pulls low for a carrier mark. */
        if (e->dev.ir_gpio) {
            uint8_t rb = (uint8_t)(1u << e->dev.ir_gpio_rx_bit);
            v |= rb;
            if (e->irg_rx_marking) v &= (uint8_t)~rb;
        }
        mem_io_log_touch(e, a, 0, v, 1);
        return v;
    }
    /* Reading IR RX data clears the ready flag. */
    if (a == IR_RXDATA) {
        uint8_t v = e->ioram[a - e->dev.io_base];
        IOB(IR_STAT) &= (uint8_t)~0x01u;
        if (e->ir_log)
            fprintf(stderr, "[ir%c] rd B11 = %02x (rx-ready cleared)\n",
                    e->core_id ? 'B' : 'A', v);
        mem_io_log_touch(e, a, 0, v, 1);
        return v;
    }
    if (a == IR_STAT) {
        uint8_t s = e->ioram[a - e->dev.io_base];
        /* TX ready stays low while a byte is shifting out. */
        if (e->ir_fast || e->cycles >= e->ir_tx_ready_at) s |= 0x02u;
        else                                             s &= (uint8_t)~0x02u;
        mem_io_log_touch(e, a, 0, s, 1);
        return s;
    }
    if (e->ir_log && a >= IR_BASE && a <= IR_LAST) {
        static uint64_t seen[64]; static int n;
        uint64_t key = ((uint64_t)e->pc << 16) | a;
        int k = 0; for (; k < n; k++) if (seen[k] == key) break;
        if (k == n && n < 64) { seen[n++] = key;
            fprintf(stderr, "[ir%c] rd %08x -> %02x pc=%08x\n",
                    e->core_id ? 'B' : 'A', a, e->ioram[a - e->dev.io_base], e->pc); }
    }
    uint8_t v = e->ioram[a - e->dev.io_base];
    mem_io_log_touch(e, a, 0, v, 1);
    return v;
}

/* Button edges raise ITC port-input flags 0-2. */
void IRAM_ATTR periph_buttons(Emu *e, uint8_t mask)
{
    if (e->l27.on) { l27_buttons(e, mask); return; }
    uint8_t newly = mask & (uint8_t)~e->btn_mask & 7;
    e->btn_mask = mask & 7;
    if (newly) {
        if (e->btn_log) {
            unsigned gate = 0, ca = 0, cb = 0, cc = 0;
            if (e->btn_gate_addr &&
                e->btn_gate_addr - e->dev.dstram_base < e->dev.dstram_size)
                gate = e->dstram[e->btn_gate_addr - e->dev.dstram_base];
            if (e->btn_cnt_addr &&
                e->btn_cnt_addr + 2 - e->dev.a0ram_base < e->dev.a0ram_size) {
                uint32_t o = e->btn_cnt_addr - e->dev.a0ram_base;
                ca = e->a0ram[o]; cb = e->a0ram[o + 1]; cc = e->a0ram[o + 2];
            }
            fprintf(stderr, "[btn] EDGE %s%s%s  gate=%02x cnt A/B/C=%02x/%02x/%02x"
                            "  %s  t=%.3fs cyc=%llu\n",
                    (newly & 1) ? "A" : "", (newly & 2) ? "B" : "",
                    (newly & 4) ? "C" : "", gate, ca, cb, cc,
                    !e->btn_cnt_addr ? "gates not mapped for this device"
                    : gate ? "gated: modal routine busy"
                         : ((newly & 1) && ca) || ((newly & 2) && cb) ||
                           ((newly & 4) && cc)
                           ? "gated: previous press not consumed" : "should act",
                    e->emu_secs, (unsigned long long)e->cycles);
        }
        IOB(0x300280) |= newly;
        itc_scan(e);
    }
}

/* T16 channels are eight bytes: compare A/B, counter, then control.
 * ITC uses bits 2/3 for even channels and 6/7 for odd channels.
 * Timer B/A vectors are 30/31, then increase by four per channel. */
static const uint32_t presc_div[8] = {1, 2, 4, 16, 64, 256, 1024, 4096};
int t16_extra_shift[6] = {0, 0, 0, 0, 0, 0};   /* overridable through the environment */

static void IRAM_ATTR t16_set_flag(Emu *e, int x, int is_a)
{
    uint32_t freg = 0x300282 + (uint32_t)(x / 2);
    int bit = (x & 1) ? (is_a ? 7 : 6) : (is_a ? 3 : 2);
    IOB(freg) |= (uint8_t)(1u << bit);
    if (!is_a) e->t16_fires[x]++;
}

static void IRAM_ATTR t16_run(Emu *e, int x, uint32_t clocks)
{
    uint32_t base = 0x300780 + (uint32_t)x * 8;
    uint16_t cra = (uint16_t)(IOB(base) | (IOB(base + 1) << 8));
    uint16_t crb = (uint16_t)(IOB(base + 2) | (IOB(base + 3) << 8));
    T16 *t = &e->t16[x];
    /* Advance straight from one compare event to the next (same result as counting clock by clock). */
    while (clocks) {
        uint32_t c = t->counter;
        uint32_t step = crb > c ? (uint32_t)crb - c : 1;
        if (cra && !t->a_fired) { uint32_t da = cra > c ? (uint32_t)cra - c : 1; if (da < step) step = da; }
        if (step > clocks) step = clocks;
        c += step; clocks -= step;
        t->counter = (uint16_t)c;
        /* Presets may pass a compare value, so >= means due. Latch each edge once. */
        if (cra && !t->a_fired && c >= cra) {
            t16_set_flag(e, x, 1);
            t->a_fired = 1;
        }
        if (c >= crb) {
            t16_set_flag(e, x, 0);
            t->counter = 0;
            t->a_fired = 0;
        }
    }
    IOB(base + 4) = (uint8_t)t->counter;
    IOB(base + 5) = (uint8_t)(t->counter >> 8);
}

/* link debugging: last 512 IR pulses sent / received by the IR model (mark us, gap us, emulated time in 0.1 ms), buffer set by the sketch (PSRAM) */
uint16_t *irlog; uint32_t irlog_n_tx, irlog_n_rx, *irlog_t;
double irg_code_at = -100.0;                       /* emulated time the CPU was last seen inside the IR driver code (sketch: ends the 4x tick rate once the game has left it) */
uint32_t irg_late_n, irg_late_max_us, irg_late_span, irg_late_pc, irg_late_hz;                  /* received pulses that started late (>200 us), worst case */
#define IRLOG_PUT(base, n, m, g) do { if (irlog) { uint32_t k_ = (n) & 511; irlog[(base) + 2 * k_] = (uint16_t)(m); irlog[(base) + 2 * k_ + 1] = (uint16_t)(g); if (irlog_t) irlog_t[((base) ? 512 : 0) + k_] = (uint32_t)(e->emu_secs * 10000.0); (n)++; } } while (0)

/* Cycles from now until the n-th (n >= 1) compare event of 16-bit timer x, counting exactly as periph_tick + t16_run
 * would (including cycles not yet handed to periph_tick). 0 = timer stopped. Used by linkff's IR carrier shortcut. */
uint64_t periph_t16_event_cycles(Emu *e, int x, uint32_t n)
{
    uint32_t base = 0x300780 + (uint32_t)x * 8;
    if (!(IOB(base + 6) & 1)) return 0;
    uint8_t ck = IOB(0x3007E0 + (uint32_t)x * 2);
    if (!(ck & 8)) return 0;
    uint16_t cra = (uint16_t)(IOB(base) | (IOB(base + 1) << 8));
    uint16_t crb = (uint16_t)(IOB(base + 2) | (IOB(base + 3) << 8));
    if (!crb) return 0;
    uint64_t div = (uint64_t)presc_div[ck & 7] << t16_extra_shift[x];
    T16 *t = &e->t16[x];
    uint64_t acc = t->accum + (e->cycles - e->last_tick);
    uint64_t pend = acc / div; acc -= pend * div;          /* whole clocks already due: apply them first */
    uint32_t c = t->counter; int af = t->a_fired;
    uint64_t k = 0;                                        /* clocks after "now" */
    for (;;) {
        uint32_t step = crb > c ? (uint32_t)crb - c : 1;
        int a_next = 0;
        if (cra && !af) { uint32_t da = cra > c ? (uint32_t)cra - c : 1; if (da <= step) { step = da; a_next = 1; } }
        if (pend) { uint64_t s = step < pend ? step : pend; pend -= s; c += (uint32_t)s; if (s < step) continue; }
        else { k += step; c += step; }
        if (a_next && c >= cra) { af = 1; continue; }     /* compare A: not the carrier tick (the IRQ comes from B) */
        else if (c >= crb) { c = 0; af = 0; }
        else continue;
        if (k == 0) continue;                              /* an event inside the already-due clocks: not "future" */
        if (--n == 0) return (div - acc) + (k - 1) * div;
    }
}

/* Compare events of 16-bit timer x that set the flags in `which` (1 = compare B, 2 = compare A), counted exactly like
 * periph_t16_event_cycles: returns how many fall strictly before `limit` cycles from now (at most maxn), *last = cycles
 * from now to the last of them. Used by linkff's IR receive shortcut (2026-10-17). */
uint32_t periph_t16_events_before(Emu *e, int x, int which, uint64_t limit, uint32_t maxn, uint64_t *last)
{
    *last = 0;
    uint32_t base = 0x300780 + (uint32_t)x * 8;
    if (!(IOB(base + 6) & 1) || !maxn) return 0;
    uint8_t ck = IOB(0x3007E0 + (uint32_t)x * 2);
    if (!(ck & 8)) return 0;
    uint16_t cra = (uint16_t)(IOB(base) | (IOB(base + 1) << 8));
    uint16_t crb = (uint16_t)(IOB(base + 2) | (IOB(base + 3) << 8));
    if (!crb) return 0;
    uint64_t div = (uint64_t)presc_div[ck & 7] << t16_extra_shift[x];
    T16 *t = &e->t16[x];
    uint64_t acc = t->accum + (e->cycles - e->last_tick);
    uint64_t pend = acc / div; acc -= pend * div;
    uint32_t c = t->counter, n = 0; int af = t->a_fired;
    uint64_t k = 0;
    for (int guard = 0; guard < 200000; guard++) {
        uint32_t step = crb > c ? (uint32_t)crb - c : 1;
        if (cra && !af) { uint32_t da = cra > c ? (uint32_t)cra - c : 1; if (da < step) step = da; }
        if (pend) { uint64_t s = step < pend ? step : pend; pend -= s; c += (uint32_t)s; if (s < step) continue; }
        else { k += step; c += step; }
        int ev = 0;                                         /* same order as t16_run: A then B on the same clock */
        if (cra && !af && c >= cra) { af = 1; ev |= 2; }
        if (c >= crb) { c = 0; af = 0; ev |= 1; }
        if (!(ev & which) || k == 0) continue;
        uint64_t at = (div - acc) + (k - 1) * div;
        if (at >= limit) break;
        *last = at;
        if (++n >= maxn) break;
    }
    return n;
}

/* Cycles from now to the next interrupt any 16-bit timer other than skip_x or the RTC can raise (capped at cap). */
uint64_t periph_next_irq_cycles(Emu *e, int skip_x, uint64_t cap)
{
    for (int x = 0; x < 6; x++) {
        if (x == skip_x) continue;
        uint8_t en = IOB(0x300272 + (uint32_t)(x / 2));
        int which = (x & 1) ? ((en >> 6) & 1) | (((en >> 7) & 1) << 1) : ((en >> 2) & 1) | (((en >> 3) & 1) << 1);
        uint64_t at;
        if (which && periph_t16_events_before(e, x, which, cap, 1, &at)) cap = at;
    }
    if ((IOB(0x300277) & 4) && (IOB(0x301904) & 1)) {
        static const double period[4] = {1.0 / 64, 1.0, 60.0, 3600.0};
        double p = period[(IOB(0x301904) >> 2) & 3], hz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
        double left = (p - e->rtc_irq_frac) / (e->rtc_mult > 1 ? e->rtc_mult : 1) * hz - (double)(e->cycles - e->last_tick);
        uint64_t at = left > 0 ? (uint64_t)left : 0;
        if (at < cap) cap = at;
    }
    return adc_until_done(e, cap);
}

/* For a state that was saved while a 4U stood still for good (see ADC_CYCLES): halted for the converter's interrupt, which had come before the
 * halt, with nothing else switched on that could end it. It gets the one wake-up it missed and goes on. Returns whether that was so. */
int periph_free_halt(Emu *e)
{
    if (!e->halted || e->l27.on || e->l27.adc_acc || IOB(0x300277) != 2 || IOB(0x300270) || (IOB(0x300544) & 0x06)) return 0;
    if (periph_next_irq_cycles(e, -1, ~0ull) != ~0ull) return 0;
    e->halted = 0;
    return 1;
}

/* Cycles until the next thing that could end a busy-wait: a 16-bit timer compare, a replayed IR
 * edge or a queued link byte. Used to fast-forward the IR driver's spin loops (see linkff.h). */
uint32_t IRAM_ATTR periph_idle_cycles(Emu *e, uint32_t cap)
{
    if (e->l27.on) return cap < 1024 ? cap : 1024;   /* the m!x's timers are not modelled here: one tick at a time */
    uint64_t best = cap;
    for (int x = 0; x < 6; x++) {
        uint32_t base = 0x300780 + (uint32_t)x * 8;
        if (!(IOB(base + 6) & 1)) continue;
        uint8_t ck = IOB(0x3007E0 + (uint32_t)x * 2);
        if (!(ck & 8)) continue;
        uint32_t div = presc_div[ck & 7] << t16_extra_shift[x];
        uint16_t cra = (uint16_t)(IOB(base) | (IOB(base + 1) << 8));
        uint16_t crb = (uint16_t)(IOB(base + 2) | (IOB(base + 3) << 8));
        T16 *t = &e->t16[x];
        uint32_t d = crb > t->counter ? (uint32_t)(crb - t->counter) : 1;
        if (cra && !t->a_fired) { uint32_t da = cra > t->counter ? (uint32_t)(cra - t->counter) : 1; if (da < d) d = da; }
        uint64_t c = (uint64_t)d * div;
        c = c > t->accum ? c - t->accum : 1;
        if (c < best) best = c;
    }
    if (e->dev.ir_gpio) {
        if (e->irg_rx_have) {
            uint64_t ev = e->irg_rx_marking ? e->irg_rx_until : e->irg_rx_start;
            uint64_t c = ev > e->cycles ? ev - e->cycles : 1;
            if (c < best) best = c;
        } else if (e->link && link_rx_pending(e->link, e->core_id)) best = 1;
        if (e->irg_tx_burst && best > 256) best = 256;
    }
    return (uint32_t)adc_until_done(e, best);
}

static void IRAM_ATTR itc_consider(Emu *e, uint32_t vec, uint8_t lvl)
{
    e->wake_req = true;
    if (lvl > e->pending_level || !e->pending_irq) {
        e->pending_irq = vec; e->pending_level = lvl;
    }
}

static void IRAM_ATTR itc_scan(Emu *e)
{
    static const uint8_t vec_b[6] = {30, 34, 38, 42, 46, 50};
    e->pending_irq = 0; e->pending_level = 0; e->wake_req = false;
    /* This runs at every tick, and nearly always no enabled cause (0x300270-277) has its flag (0x300280-287) set: looked at as words first. */
#define IOW(a) (*(const mem32 *)&IOB(a))
    if (!((IOW(0x300270) & IOW(0x300280)) | (IOW(0x300274) & IOW(0x300284)) | (uint32_t)(IOB(0x3002A6) & IOB(0x3002A9) & 0x10u))) return;
    /* Port interrupts 0-3 map to vectors 16-19. */
    {
        uint8_t act = IOB(0x300270) & IOB(0x300280) & 0x0F;
        for (int p = 0; p < 4; p++) {
            if (!(act & (1u << p))) continue;
            uint8_t lr = IOB(0x300260 + (uint32_t)(p / 2));
            uint8_t lvl = (p & 1) ? (lr >> 4) & 7 : lr & 7;
            itc_consider(e, 16u + (uint32_t)p, lvl);
        }
    }
    for (int x = 0; x < 6; x++) {
        uint32_t en = 0x300272 + (uint32_t)(x / 2), fl = 0x300282 + (uint32_t)(x / 2);
        uint8_t act = IOB(en) & IOB(fl);
        int b_bit = (x & 1) ? 6 : 2, a_bit = (x & 1) ? 7 : 3;
        uint8_t lvl_reg = IOB(0x300266 + (uint32_t)(x / 2));
        uint8_t lvl = (x & 1) ? (lvl_reg >> 4) & 7 : lvl_reg & 7;
        if (act & (1u << b_bit)) itc_consider(e, vec_b[x], lvl);
        if (act & (1u << a_bit)) itc_consider(e, vec_b[x] + 1u, lvl);
    }
    /* RTC: bit 2, vector 65. */
    if (IOB(0x300277) & IOB(0x300287) & 4) {
        uint8_t lvl = (IOB(0x30026A) >> 4) & 7;
        itc_consider(e, 65, lvl ? lvl : 1);
    }
    /* A/D converter: bit 1, vector 64. */
    if (IOB(0x300277) & IOB(0x300287) & 2) {
        uint8_t lvl = IOB(0x30026A) & 7;
        itc_consider(e, 64, lvl ? lvl : 1);
    }
    /* IR port activity uses vector 68 at priority 4. */
    if (IOB(0x300277) & IOB(0x300287) & 0x08u) itc_consider(e, 68, 4);
    /* PN512 field wake uses vector 88 at priority 4. */
    if (IOB(0x3002A6) & IOB(0x3002A9) & 0x10u) itc_consider(e, 88, 4);
    /* IR bits 3/4/5 map to vectors 60/61/62. */
    {
        uint8_t act = IOB(0x300276) & IOB(0x300286);
        for (int b = 3; b <= 5; b++)
            if (act & (uint8_t)(1u << b))
                itc_consider(e, (uint32_t)(57 + b), 4);
    }
}

/* PN512 field activity latches its IRQ flag even while the interrupt is masked. */
void IRAM_ATTR periph_nfc_field_edge(Emu *e)
{
    IOB(0x3002A9) |= 0x10;
    itc_scan(e);
}

/* RTC uses BCD 24-hour counters and cyclic interrupt vector 65. */
static uint8_t bcd_inc(uint8_t v, uint8_t wrap_after)   /* returns 0xFF on wrap */
{
    v++;
    if ((v & 0xF) > 9) v = (uint8_t)((v & 0xF0) + 0x10);
    if (v > wrap_after) return 0xFF;
    return v;
}

static const uint8_t month_days[13] = {0,0x31,0x28,0x31,0x30,0x31,0x30,0x31,0x31,0x30,0x31,0x30,0x31};

static void IRAM_ATTR rtc_count_second(Emu *e)
{
    e->rtc_seconds_counted++;
    uint8_t v = bcd_inc(IOB(0x301910), 0x59);
    IOB(0x301910) = (v == 0xFF) ? 0 : v;
    if (v != 0xFF) return;
    v = bcd_inc(IOB(0x301914), 0x59);                       /* minutes */
    IOB(0x301914) = (v == 0xFF) ? 0 : v;
    if (v != 0xFF) return;
    v = bcd_inc(IOB(0x301918), 0x23);                       /* hours, 24h mode */
    IOB(0x301918) = (v == 0xFF) ? 0 : v;
    if (v != 0xFF) return;
    IOB(0x301928) = (uint8_t)((IOB(0x301928) + 1) % 7);     /* day of week */
    uint8_t mon = IOB(0x301920);
    int mi = ((mon >> 4) & 1) * 10 + (mon & 0xF);
    uint8_t dim = (mi >= 1 && mi <= 12) ? month_days[mi] : 0x31;
    if (mi == 2 && ((IOB(0x301924) & 0xF) % 4 == 0)) dim = 0x29;  /* four-year leap rule */
    v = bcd_inc(IOB(0x30191C), dim);                        /* day of month */
    IOB(0x30191C) = (v == 0xFF) ? 1 : v;
    if (v != 0xFF) return;
    v = bcd_inc(IOB(0x301920), 0x12);                       /* month */
    IOB(0x301920) = (v == 0xFF) ? 1 : v;
    if (v != 0xFF) return;
    v = bcd_inc(IOB(0x301924), 0x99);                       /* year */
    IOB(0x301924) = (v == 0xFF) ? 0 : v;
}

int IRAM_ATTR periph_speed_step(int cur, int dir)
{
    static const int ladder[] = {1, 2, 5, 10, 30, 60, 120, 300, 600};
    const int n = (int)(sizeof ladder / sizeof ladder[0]);
    if (cur < 1) cur = 1;
    if (dir > 0) {
        for (int i = 0; i < n; i++) if (ladder[i] > cur) return ladder[i];
        return cur;
    }
    for (int i = n - 1; i >= 0; i--) if (ladder[i] < cur) return ladder[i];
    return cur;
}

/* The board sketch sets this to a real-time source (microseconds). The game's calendar (seconds / minutes / hours / date) then
 * follows the wall clock instead of emulated time, so slow stretches (link exchanges, busy screens) and pauses (the switcher menu,
 * saves) no longer make the in-game clock lose time. The 1/64 s cyclic interrupt stays on emulated time. NULL = old behaviour. */
uint64_t (*rtc_wall_us)(void);
static uint64_t rtc_wall_last; static unsigned rtc_wall_n;

/* The seconds that `cycles` last. The board's CPU divides doubles in software, about a microsecond each time, and a tick has one of a few
 * lengths: they are kept, for the clock frequency they were worked out with. */
static double tick_secs(Emu *e, uint32_t cycles)
{
    static double kept[2][64];
    static uint64_t kept_for;
    uint64_t now;
    memcpy(&now, &e->cmu.mclk_hz, sizeof now);
    if (now != kept_for) { kept_for = now; memset(kept, 0, sizeof kept); }
    double *k = cycles - 1024u < 64u ? &kept[0][cycles - 1024u] : cycles - 256u < 64u ? &kept[1][cycles - 256u] : NULL;   /* the usual tick, and the IR link's */
    if (k && *(const mem32 *)((const char *)k + 4)) return *k;      /* (the upper half: 0 only in 0.0) */
    const double secs = (double)cycles / (e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz);
    if (k) *k = secs;
    return secs;
}

/* Emulated time and the calendar go on by one tick of `secs`. */
static inline void rtc_pass(Emu *e, double secs)
{
#ifndef ARDUINO
    const double was = e->emu_secs;
#endif
    e->emu_secs += secs;
#ifndef ARDUINO
    if ((double)(long long)was != (double)(long long)e->emu_secs) fflush(stderr);
#endif
    if (e->rtc_mult > 1) secs *= e->rtc_mult;   /* --rtc-mult: accelerate game time */
    double cal = secs;                           /* seconds the calendar should advance by this call */
    if (rtc_wall_us) {
        if (++rtc_wall_n & 15) return;           /* the real clock is read every 16th tick; its delta covers everything in between */
        cal = 0;
        uint64_t w = rtc_wall_us();
        if (rtc_wall_last && w > rtc_wall_last) { double d = (double)(w - rtc_wall_last) * 1e-6; cal = d > 86400.0 ? 86400.0 : d; if (e->rtc_mult > 1) cal *= e->rtc_mult; }
        rtc_wall_last = w;
    }
    if (!(IOB(0x301908) & 2) && !(IOB(0x30190C) & 1)) {     /* running, not held */
        e->rtc_sec_frac += cal;
        while (e->rtc_sec_frac >= 1.0) { e->rtc_sec_frac -= 1.0; rtc_count_second(e); }
    }
}

/* cyclic interrupt: RTCT[1:0] @0x301904 D[3:2]: 0=1/64s 1=1s 2=1min 3=1h */
static const double rtc_irq_period[4] = {1.0 / 64, 1.0, 60.0, 3600.0};

static void IRAM_ATTR rtc_tick(Emu *e, uint32_t cycles)
{
    double secs = tick_secs(e, cycles);
    rtc_pass(e, secs);
    if (e->rtc_mult > 1) secs *= e->rtc_mult;
    double p = rtc_irq_period[(IOB(0x301904) >> 2) & 3];
    e->rtc_irq_frac += secs;
    if (e->rtc_irq_frac >= p) {
        e->rtc_irq_frac -= p;
        IOB(0x301900) |= 1;                                 /* RTCIRQ status */
        if (IOB(0x301904) & 1)                              /* RTCIEN */
            IOB(0x300287) |= 4;                             /* FRTC cause flag */
    }
}

/* Session state, register activity, or peer-detect IRQ can open the link. */
static int IRAM_ATTR autolink_wanted(Emu *e)
{
    if (e->dev.nfc_pn512) return e->nfc.cmds > 0;           /* Keep an active NFC link reachable between bursts. */
    return (periph_ir_session_state(e) == 2) || (IOB(0x300277) & 0x08u) ||
           (e->ir_active_at > 0.0 && e->emu_secs - e->ir_active_at < 5.0);
}

/* The same question from the app, which turns the radio off when nobody needs it any more. */
int periph_link_wanted(Emu *e) { return autolink_wanted(e); }

static void IRAM_ATTR autolink_tick(Emu *e)
{
    Link *l = &e->auto_link_storage;
    /* A standby GPIO-IR receiver only reveals itself by polling inside the
     * profile's connect-driver PC range. */
    if (e->dev.ir_code_lo &&
        e->pc >= e->dev.ir_code_lo && e->pc < e->dev.ir_code_hi) {
        e->ir_active_at = e->emu_secs;
        irg_code_at = e->emu_secs;
    }
    if (!autolink_wanted(e)) {
        /* Keep established links open across menu pauses. */
        if ((l->listening || l->joining) && !l->net) {
            link_close(l);
            fprintf(stderr, "[link] no peer arrived - stopped listening.\n");
        }
        return;
    }

    /* Poll the socket on real time, not emulated time. The 4U can run its
     * low-power clock much faster than wall time after a resume, which would
     * make us poll far too often. These timestamps stay outside Emu so a
     * snapshot cannot bring an old host-time value back with it. */
    static uint64_t poll_ms_last, begin_ms_last;
    if (e->link && !l->hub) return;      /* linked, nothing to poll: skip the clock read (this runs every tick) */
    uint64_t now_ms = link_now_us() / 1000;
    if (e->link) {
        /* Hubs remain open for additional devices. */
        if (l->hub && l->listening &&
            host_interval_due(now_ms, &poll_ms_last, 100))
            link_auto_poll(l);
        return;
    }
    if (l->listening || l->joining) {
        if (host_interval_due(now_ms, &poll_ms_last, 100) &&
            link_auto_poll(l)) {
            e->link = l;
            e->core_id = 0;
        }
        return;
    }
    if (!host_interval_due(now_ms, &begin_ms_last, 500)) return;
    link_reset(l);
    if (link_auto_begin(l, e->auto_link_port)) {
        e->link = l;
        e->core_id = 0;
    }
}

/* GPIO IR sends little-endian {gap_us u16, mark_us u16} events. The 150 us
 * close and demodulator stretch preserve the firmware's bit slicing. */
#define IRG_CLOSE_US 150.0
#define IRG_DEMOD_STRETCH_US 150.0

static uint64_t IRAM_ATTR irg_us2cyc(Emu *e, double us)
{
    double mclk = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
    return (uint64_t)(us * mclk / 1e6);
}

static void IRAM_ATTR irg_tick(Emu *e)
{
    /* Close a TX burst after carrier toggling stops. */
    if (e->irg_tx_burst &&
        e->cycles - e->irg_tx_last_edge > irg_us2cyc(e, IRG_CLOSE_US)) {
        double mclk = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
        uint64_t markc = e->irg_tx_last_edge - e->irg_tx_start;
        uint64_t gapc  = e->irg_tx_prev_end
                       ? e->irg_tx_start - e->irg_tx_prev_end : UINT64_MAX;
        uint32_t mark_us = (uint32_t)(markc * 1e6 / mclk);
        double   gap_d   = gapc == UINT64_MAX ? 65535.0 : gapc * 1e6 / mclk;
        uint32_t gap_us  = gap_d > 65535.0 ? 65535u : (uint32_t)gap_d;
        if (mark_us > 65535u) mark_us = 65535u;
        e->irg_tx_prev_end = e->irg_tx_last_edge;
        e->irg_tx_burst = 0;
        e->irg_tx_events++;
        IRLOG_PUT(0, irlog_n_tx, mark_us, gap_us);
        e->ir_active_at = e->emu_secs;
        if (e->ir_log)
            fprintf(stderr, "[ir%c] GPIO TX#%llu mark=%uus gap=%uus t=%.6f\n",
                    e->core_id ? 'B' : 'A', (unsigned long long)e->irg_tx_events,
                    mark_us, gap_us, e->emu_secs);
        if (e->link) {
            /* Collisions use the mark duration as wire time. */
            link_set_tx_byte_us(e->link, mark_us);
            link_tx(e->link, e->core_id, (uint8_t)gap_us);
            link_tx(e->link, e->core_id, (uint8_t)(gap_us >> 8));
            link_tx(e->link, e->core_id, (uint8_t)mark_us);
            link_tx(e->link, e->core_id, (uint8_t)(mark_us >> 8));
        }
    }
    while (!e->irg_rx_have && e->link && link_rx_pending(e->link, e->core_id)) {
        int b = link_rx(e->link, e->core_id);
        if (b < 0) break;
        e->irg_evt[e->irg_evt_n++] = (uint8_t)b;
        if (e->irg_evt_n == 4) {
            e->irg_evt_n = 0;
            e->irg_rx_gap_us  = (uint32_t)e->irg_evt[0] | ((uint32_t)e->irg_evt[1] << 8);
            e->irg_rx_mark_us = (uint32_t)e->irg_evt[2] | ((uint32_t)e->irg_evt[3] << 8);
            e->irg_rx_have = 1;
            /* Start after the sender's gap, accounting for time already idle. */
            /* 65535 means "idle for a long time" (the first burst of a session): start right away
             * instead of replaying 65 ms of silence, which would leave the receiver permanently behind. */
            uint64_t start = e->irg_rx_gap_us >= 65535u ? e->cycles
                           : e->irg_v_end + irg_us2cyc(e, (double)e->irg_rx_gap_us);
            if (start < e->cycles && e->irg_rx_gap_us < 65535u) {      /* link debugging: pulse loaded after its start time */
                double hz = e->cmu.mclk_hz > 0 ? e->cmu.mclk_hz : e->dev.osc3_hz;
                uint32_t us = (uint32_t)((double)(e->cycles - start) * 1e6 / hz);
                if (us > 200) { irg_late_n++; if (us > irg_late_max_us) { irg_late_max_us = us; irg_late_span = (uint32_t)(e->cycles - e->last_tick); irg_late_pc = e->pc; irg_late_hz = (uint32_t)hz; } }
            }
            e->irg_rx_start = start > e->cycles ? start : e->cycles;
            /* Stretch the low envelope without shifting the next gap. */
            e->irg_rx_until = e->irg_rx_start +
                irg_us2cyc(e, (double)e->irg_rx_mark_us + IRG_DEMOD_STRETCH_US);
        }
    }
    if (e->irg_rx_have) {
        if (!e->irg_rx_marking && e->cycles >= e->irg_rx_start) {
            e->irg_rx_marking = 1;
            e->ir_active_at = e->emu_secs;
            e->irg_rx_events++;
            IRLOG_PUT(1024, irlog_n_rx, e->irg_rx_mark_us, e->irg_rx_gap_us);
            if (e->ir_log)
                fprintf(stderr, "[ir%c] GPIO RX#%llu mark=%uus gap=%uus t=%.6f\n",
                        e->core_id ? 'B' : 'A', (unsigned long long)e->irg_rx_events,
                        e->irg_rx_mark_us, e->irg_rx_gap_us, e->emu_secs);
        }
        if (e->irg_rx_marking && e->cycles >= e->irg_rx_until) {
            e->irg_rx_marking = 0;
            /* The next gap starts at the unstretched end of the optical mark. */
            e->irg_v_end = e->irg_rx_start + irg_us2cyc(e, (double)e->irg_rx_mark_us);
            e->irg_rx_have = 0;
        }
    }
}

/* The 16-bit timers that run go on by `cycles`. */
static void IRAM_ATTR t16_pass(Emu *e, uint32_t cycles)
{
    for (int x = 0; x < 6; x++) {
        uint32_t ctl = 0x300780 + (uint32_t)x * 8 + 6;
        uint8_t c = IOB(ctl);
        if (!(c & 1)) continue;                           /* PRUN */
        /* Timer clocks use MCLK-derived prescalers. */
        T16 *t = &e->t16[x];
        uint8_t ck = IOB(0x3007E0 + (uint32_t)x * 2);
        if (!(ck & 8)) continue;                          /* prescaler off */
        t->accum += cycles;
        uint32_t div = presc_div[ck & 7] << t16_extra_shift[x];
        uint32_t clocks = t->accum / div;
        t->accum -= clocks * div;
        if (clocks) t16_run(e, x, clocks > 65536 ? 65536 : clocks);
    }
}

/* Cycles until the first compare event of a 16-bit timer that runs (at most `cap`): a tick that ends before it sets no flag. */
static uint32_t IRAM_ATTR t16_until_event(Emu *e, uint32_t cap)
{
    for (int x = 0; x < 6; x++) {
        const uint32_t base = 0x300780 + (uint32_t)x * 8;
        const uint8_t ck = IOB(0x3007E0 + (uint32_t)x * 2);
        if (!(IOB(base + 6) & 1) || !(ck & 8)) continue;
        const uint32_t cra = (uint32_t)(IOB(base) | (IOB(base + 1) << 8)), crb = (uint32_t)(IOB(base + 2) | (IOB(base + 3) << 8));
        const T16 *t = &e->t16[x];
        const uint32_t c = t->counter;
        uint32_t clocks = crb > c ? crb - c : 1;          /* (as in t16_run) */
        if (cra && !t->a_fired) { const uint32_t a = cra > c ? cra - c : 1; if (a < clocks) clocks = a; }
        const uint32_t cycles = clocks * (presc_div[ck & 7] << t16_extra_shift[x]) - t->accum;   /* (accum is always less than one clock) */
        if (cycles < cap) cap = cycles;
    }
    return cap;
}

/* While the CPU stands still (halted, waiting out a native routine's time, in a loop known to do nothing) most ticks find nothing to do:
 * they were half of the board's work in a room where nothing moves, 13,000 of the P's 18,000 a second. This lets up to `max` of them pass
 * in one go, as long as no timer compare, no clock interrupt and nothing on the air comes up, and leaves exactly what as many calls of
 * periph_tick would have left. Only right after a tick, before the CPU has run. Returns how many passed; 0: the next one needs periph_tick. */
uint32_t IRAM_ATTR periph_quiet_ticks(Emu *e, uint32_t tick, uint32_t max)
{
    if (e->cycles != e->last_tick || e->l27.on || e->link || e->ir_log || e->rtc_mult > 1) return 0;
    if (e->ir_tx_ready_at || e->irg_tx_burst || e->irg_rx_have || e->l27.adc_acc) return 0;
    if (e->dev.nfc_pn512) {
        const Pn512 *n = &e->nfc;
        if (n->txq_r != n->txq_w || n->pend_n || n->tag_out_n || n->air_r < n->air_n) return 0;
        if (e->nfc_probe_at || e->nfc_probe_until || e->nfc_vpeer) return 0;
    } else if (IOB(IR_STAT) & 0x01u) return 0;            /* a received byte nobody has read yet */
    if (e->auto_link) {
        const Link *l = &e->auto_link_storage;
        if (l->listening || l->joining || autolink_wanted(e)) return 0;
        if (e->dev.ir_code_lo && e->pc >= e->dev.ir_code_lo && e->pc < e->dev.ir_code_hi) return 0;
    }
    uint32_t n = (t16_until_event(e, 0x10000000u) - 1) / tick;
    if (n > max) n = max;
    if (!n) return 0;
    const double secs = tick_secs(e, tick), p = rtc_irq_period[(IOB(0x301904) >> 2) & 3];
    uint32_t k = 0;
    for (; k < n; k++) {
        const double f = e->rtc_irq_frac + secs;
        if (f >= p) break;                                /* the clock's interrupt: in a tick of its own */
        e->rtc_irq_frac = f;
        rtc_pass(e, secs);
    }
    if (!k) return 0;
    e->cycles += k * tick; e->last_tick = e->cycles;
    t16_pass(e, k * tick);
    return k;
}

/* Cycles a halted chip may be moved on before its next peripheral tick: `tick` for all but the m!x (see l27_halt_cycles). */
uint32_t IRAM_ATTR periph_halt_cycles(Emu *e, uint32_t tick)
{
    return e->l27.on ? l27_halt_cycles(e, tick, (uint32_t)(e->cycles - e->last_tick)) : tick;
}

void IRAM_ATTR periph_tick(Emu *e, uint32_t cycles)
{
    if (e->l27.on) { l27_tick(e, cycles); return; }
    rtc_tick(e, cycles);
    if (e->ir_log) link_ir_pc_sample(e);
    if (e->ir_tx_ready_at && e->cycles >= e->ir_tx_ready_at) {
        e->ir_tx_ready_at = 0;
        ir_tx_done_raise(e);
    }
    if (e->auto_link) autolink_tick(e);
    if (e->dev.nfc_pn512) { nfc_pump(e); pn512_ca_tick(e); }
    if (e->ir_log) {
        uint8_t m = periph_ir_session_state(e);
        if (m != e->ir_mode_last) {
            fprintf(stderr, "[ir%c] IR MODE %u -> %u pc=%08x t=%.6f\n",
                    e->core_id ? 'B' : 'A', e->ir_mode_last, m, e->pc, e->emu_secs);
            e->ir_mode_last = m;
        }
    }
    if (e->dev.ir_gpio)
        irg_tick(e);
    else if (!e->dev.nfc_pn512)
        ir_rx_poll(e);
    if (e->l27.adc_acc) adc_tick(e, cycles);
    t16_pass(e, cycles);
    itc_scan(e);
}

#include "l27.h"
