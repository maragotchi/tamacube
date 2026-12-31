/* The Tamagotchi m!x: the Epson S1C33L27's peripherals, as far as the m!x firmware uses them.
 *
 * The m!x has the same C33 PE core as the P's / iD L / 4U, but on a different chip, the S1C33L27, whose peripherals sit at
 * other addresses and work differently. This file is that chip; periph.h hands every I/O access over to it while
 * e->l27.on is set, and the P's peripherals there never see an m!x.
 *
 * Worked out with Mara's mixemu (her bring-up of the m!x on the PC) and checked against the S1C33L27 Technical Manual.
 * What the firmware uses:
 *   - the ITC: levels only (0x300210 + vector - 16); the flags and enables are in each peripheral, and a cause interrupts
 *     when flag & enable and its level is above the CPU's.
 *   - port interrupt FPT0-3 (vector 16): the three keys. FPT0/1/2 = A/B/C, read at 0x300302 bits 2/3/4 (active low);
 *     flags 0x30034A (write 1 to clear: the key handler ends with `bset [0x30034a],0`), mask 0x300348, polarity 0x300344,
 *     edge/level 0x300346.
 *   - T16A6 (vectors 26-29), four channels at 0x301160 + 0x10 * ch: channel 0 is the firmware's 128 Hz tick, channel 2 the
 *     piezo, channel 3 a steady 27 kHz output.
 *   - T8F (vectors 30 / 31), six 8-bit timers at 0x301100 + 0x10 * ch.
 *   - ADC10 (vector 32): the battery check that gates the boot; it always reads a full battery here.
 *   - RTC (vector 33): the calendar at 0x300A04-0x300A0A (BCD) and the cyclic interrupt.
 * The integrated LCD controller is not used: the panel is an ILI9163 on the 0x600000 bus like the P's (lcd.h). */

#define L27_IO(a) e->ioram[(a) - 0x300000u]

#define L27_FPT_POL   0x300344u
#define L27_FPT_MOD   0x300346u
#define L27_FPT_MSK   0x300348u
#define L27_FPT_FLG   0x30034Au
#define L27_KEYS      0x300302u   /* P1: A/B/C on bits 2/3/4, low while pressed */
#define L27_AUX       0x300306u   /* P3 bit 3: a fourth input line, never pulled low here */
#define L27_T16(ch)   (0x301160u + 0x10u * (uint32_t)(ch))
#define L27_T8F(ch)   (0x301100u + 0x10u * (uint32_t)(ch))
#define L27_ADC_DATA  0x301300u
#define L27_ADC_CTL   0x301304u
#define L27_ADC_FLG   0x301305u
#define L27_RTC_FLG   0x300A00u
#define L27_RTC_MODE  0x300A01u
#define L27_RTC_CNTL0 0x300A02u
#define L27_RTC_CNTL1 0x300A03u
#define L27_RTC_SEC   0x300A04u   /* then MIN, HOUR, DAY, MONTH, YEAR, WEEK */

/* A conversion takes this long and always reads 848 of 1023: well above the firmware's low-battery line (739). */
#define L27_ADC_CYCLES 2000u
#define L27_ADC_LEVEL  0x0350u

/* T8F counts at the manual's rate, PCLK / 2^DF (table 15.2.1: DF 0xE = 1/16384). Mara's mixemu halves it (2^(DF+1)) to make the
 * clock-set blink flip once a second, reading her real-unit "1 Hz" as one flip per second. Side-by-side videos of a real m!x
 * and the board (2026-12-13, star catch and rainbow paint) showed the board's title and game screens 1.4 to 1.6 times too long
 * with the halved rate, so it is back to the manual: the blink now flips twice a second, a 1 Hz on/off cycle. */
#ifndef L27_T8F_SHIFT
#define L27_T8F_SHIFT 0
#endif

/* ---- UART (0x300E10-15) in IrDA mode: how downloads arrive (the Download screen listens with RXEN, RIEN and IRMD set) ----
 * Transmit is always ready: each byte the game writes goes to l27u.tx (the board's or the PC test's download sender). Bytes for the
 * game wait in l27u.q and move into the two-byte receive buffer one at a time, L27_UART_BYTE_CYC apart (one 115,200-baud byte;
 * slower rates are not modelled). Kept out of Emu so a saved game stays loadable across builds (2026-12-13). */
#define L27_UART_ST   0x300E10u
#define L27_UART_TXD  0x300E11u
#define L27_UART_RXD  0x300E12u
#define L27_UART_CTL  0x300E14u
#define L27_UART_BYTE_CYC 2604u
#define L27_UART_QN 4096
static struct {
    void (*tx)(Emu *e, uint8_t byte);   /* the sender's receive side; NULL: the bytes go nowhere */
    uint8_t q[L27_UART_QN]; uint16_t r, w;   /* bytes on their way to the game */
    uint8_t buf[2]; uint8_t n;          /* the receive data buffer */
    uint8_t err;                        /* FER/PER/OER as read */
    uint32_t acc;                       /* cycles since the last byte moved in */
    uint8_t quick;                      /* queued bytes move in as soon as there is room (mix_ir_quick) */
} l27u;
static int l27_uart_push(const uint8_t *p, int len)   /* queues bytes for the game; returns how many fitted */
{
    int k = 0;
    for (; k < len; k++) {
        const uint16_t nw = (uint16_t)((l27u.w + 1) % L27_UART_QN);
        if (nw == l27u.r) break;
        l27u.q[l27u.w] = p[k]; l27u.w = nw;
    }
    return k;
}
static int l27_uart_pending(void) { return (l27u.w - l27u.r + L27_UART_QN) % L27_UART_QN + l27u.n; }
/* The toy-to-toy link (play, fortune, item exchange, propose, and a Meets / On's "TAMA m!x" entry) goes through this port too: the
 * game carries the same IrDA stack as the Meets / On (search, connection, OBEX file transfer) and only needs its bytes taken to the
 * other toy's game and that one's brought here. Between two devices they go over the radio (app/mix_link.cpp); the PC test joins two
 * games through the same four functions (logs/dec_update_1227/mix_link). */
void mix_ir_attach(void (*tx)(Emu *e, uint8_t byte)) { l27u.tx = tx; }                       /* who gets the bytes the game sends */
int  mix_ir_on(const Emu *e) { return e->l27.on && (e->ioram[L27_UART_CTL - 0x300000u] & 1); }   /* the game has the port in use */
int  mix_ir_room(void) { return L27_UART_QN - 1 - (l27u.w - l27u.r + L27_UART_QN) % L27_UART_QN; }
int  mix_ir_receive(const uint8_t *p, int n) { return l27_uart_push(p, n); }                 /* bytes from the other toy; returns how many fitted */
void mix_ir_drop(void) { l27u.r = l27u.w; }                                                  /* what waits is from an earlier link */
/* At the line's own pace (one byte every three ticks) each byte's interrupt wakes the game's main loop for a whole round, and a link
 * costs about 55 million instructions over the two toys: more than half a minute on two devices. With quick on, queued bytes fill the
 * two-byte receive buffer whenever it has room, also right after the game read one, so its interrupt takes a frame in one go: a
 * third fewer instructions, the same bytes exchanged (PC test of two games, 2026-12-28). A byte is never lost to an overrun this way. */
void mix_ir_quick(int on) { l27u.quick = (uint8_t)(on != 0); }
static inline void l27_uart_refill(void)
{
    while (l27u.n < 2 && l27u.r != l27u.w) { l27u.buf[l27u.n++] = l27u.q[l27u.r]; l27u.r = (uint16_t)((l27u.r + 1) % L27_UART_QN); }
}
static int IRAM_ATTR l27_uart_irq(Emu *e)
{
    const uint8_t ctl = L27_IO(L27_UART_CTL);
    if (!(ctl & 1)) return 0;
    if ((ctl & 0x10)) return 1;                                     /* TIEN: the transmit buffer is always empty */
    if ((ctl & 0x20) && l27u.n >= ((ctl & 2) ? 2 : 1)) return 1;    /* RIEN, RBFI */
    if ((ctl & 0x40) && l27u.err) return 1;                         /* REIEN */
    return 0;
}

static void IRAM_ATTR l27_itc_scan(Emu *e)
{
    uint32_t vec = 0;
    uint8_t lvl = 0;
    /* in vector order, and only a higher level replaces: at equal levels the lower vector is taken first */
#define L27_CONSIDER(cond, v, lvl_addr) do { if (cond) { uint8_t l_ = L27_IO(lvl_addr) & 7; if (l_ > lvl) { lvl = l_; vec = (v); } } } while (0)
    L27_CONSIDER(L27_IO(L27_FPT_FLG) & L27_IO(L27_FPT_MSK) & 0x0F, 16, 0x300210u);
    for (int ch = 0; ch < 4; ch++)
        L27_CONSIDER(L27_IO(L27_T16(ch) + 0xC) & L27_IO(L27_T16(ch) + 0xA) & 0x3F, 26 + (uint32_t)ch, 0x30021Au + (uint32_t)ch);
    int even = 0, odd = 0;
    for (int ch = 0; ch < 6; ch++)
        if ((L27_IO(L27_T8F(ch) + 8) & 1) && (L27_IO(L27_T8F(ch) + 9) & 1)) {
            if (ch & 1) odd = 1; else even = 1;
        }
    L27_CONSIDER(even, 30, 0x30021Eu);
    L27_CONSIDER(odd, 31, 0x30021Fu);
    L27_CONSIDER((L27_IO(L27_ADC_FLG) & 0x02) && (L27_IO(L27_ADC_CTL) & 0x10), 32, 0x300220u);
    L27_CONSIDER((L27_IO(L27_RTC_FLG) & 1) && (L27_IO(L27_RTC_MODE) & 1), 33, 0x300221u);
    L27_CONSIDER(l27_uart_irq(e), 34, 0x300222u);
#undef L27_CONSIDER
    e->pending_irq = vec;
    e->pending_level = lvl;
}

/* The key lines into FPT0-3 and their interrupt flags: an edge to the selected polarity sets a flag in edge mode; in level
 * mode the flag is set for as long as the line is at that level (so it comes back after the handler clears it). */
static void IRAM_ATTR l27_pins_update(Emu *e)
{
    const uint8_t now = (uint8_t)(0x0Fu & ~(e->btn_mask & 7u));   /* 1 = high; a pressed key pulls its line low; FPT3 stays high */
    const uint8_t pol = L27_IO(L27_FPT_POL), mod = L27_IO(L27_FPT_MOD);
    uint8_t set = 0;
    for (int n = 0; n < 4; n++) {
        const uint8_t bit = (uint8_t)(1u << n);
        const int level = (now & bit) != 0, was = (e->l27.pins & bit) != 0, want = (pol & bit) != 0;
        if (mod & bit) { if (level != was && level == want) set |= bit; }
        else if (level == want) set |= bit;
    }
    e->l27.pins = now;
    L27_IO(L27_FPT_FLG) |= set;
}

/* The piezo is T16A6 channel 2 (its output on, compare A within the period): pitch = timer clock / (CCB + 1). The notes
 * land on the scale with the 30 MHz clock (the boot jingle is C6 D6 E6 F6 G6 A6 C7). The firmware silences it with CCA
 * above CCB, and leaves the channel running. */
static void IRAM_ATTR l27_sound_update(Emu *e)
{
    const uint32_t b = L27_T16(2);
    const uint32_t ccb = L27_IO(b + 8) | ((uint32_t)L27_IO(b + 9) << 8), cca = L27_IO(b + 6) | ((uint32_t)L27_IO(b + 7) << 8);
    const uint8_t on = (L27_IO(b) & 1) && (L27_IO(b + 4) & 0x10) && cca != 0 && cca <= ccb;
    const double hz = e->dev.osc3_hz;
    const float freq = (float)(hz / (double)(1u << (L27_IO(b + 1) & 0xF)) / (double)(ccb + 1));
    if (on == e->tone_on && (!on || freq == e->tone_freq)) return;
    e->tone_on = on; e->tone_freq = freq;
    struct ToneEv *ev = &e->tone_ev[e->tone_ev_w % TONE_EV_N];
    ev->cyc = e->cycles; ev->t = e->emu_secs + (double)(e->cycles - e->last_tick) / hz; ev->freq = freq; ev->on = on;
    ev->duty = (float)cca / (float)(ccb + 1);
    e->tone_ev_w++;
    if (e->tone_log)
        fprintf(stderr, "[tone] %10.2fms => %s %.1fHz\n", e->cycles * 1000.0 / hz, on ? "ON " : "off", freq);
}

static uint8_t IRAM_ATTR l27_read8(Emu *e, uint32_t a)
{
    if (a == L27_KEYS) return (uint8_t)((L27_IO(a) | 0x1Cu) & ~((e->btn_mask & 7u) << 2));
    if (a == L27_AUX) return (uint8_t)(L27_IO(a) | 0x08u);
    if (a == L27_RTC_CNTL1) return (uint8_t)(L27_IO(a) & ~0x02u);   /* RTCBSY: the counters are never busy */
    if (a == L27_UART_ST) return (uint8_t)(l27u.err | (l27u.n >= 2 ? 0x08u : 0) | (l27u.n ? 0x02u : 0) | 0x01u);
    if (a == L27_UART_RXD) {
        if (!l27u.n) return 0;
        const uint8_t v = l27u.buf[0];
        l27u.buf[0] = l27u.buf[1]; l27u.n--;
        if (l27u.quick) l27_uart_refill();
        l27_itc_scan(e);
        return v;
    }
    return L27_IO(a);
}

static int IRAM_ATTR l27_is_flag(uint32_t a)   /* write 1 to clear */
{
    if (a == L27_FPT_FLG || a == L27_RTC_FLG || a == L27_ADC_FLG) return 1;
    if (a - 0x30116Cu < 0x40u && (a & 0xF) == 0xC) return 1;        /* T16A6 IFLG */
    if (a - 0x301108u < 0x60u && (a & 0xF) == 0x8) return 1;        /* T8F INT, low byte: T8FIF */
    return 0;
}

static void IRAM_ATTR l27_write8(Emu *e, uint32_t a, uint8_t v)
{
    if (a == L27_UART_ST) { l27u.err &= (uint8_t)~(v & 0x70u); l27_itc_scan(e); return; }   /* the error flags: write 1 to clear */
    if (a == L27_UART_TXD) { if (l27u.tx) l27u.tx(e, v); l27_itc_scan(e); return; }
    if (a == L27_UART_CTL && !(v & 1)) { l27u.n = 0; l27u.err = 0; }                         /* RXEN off empties the buffer */
    if (l27_is_flag(a)) L27_IO(a) &= (uint8_t)~v;
    else L27_IO(a) = v;
    if (a - 0x301160u < 0x40u) {                                     /* T16A6 */
        if ((a & 0xF) == 0 && (v & 2)) {                             /* PRESET: the counter to 0, the bit reads 0 */
            L27_IO(a) &= (uint8_t)~0x02u; L27_IO(a + 2) = 0; L27_IO(a + 3) = 0;
            e->l27.t16_acc[(a - 0x301160u) >> 4] = 0;
        }
        if (e->tone_log)
            fprintf(stderr, "[t16a] %llu %06x <- %02x pc=%08x\n", (unsigned long long)e->cycles, (unsigned)a, v, e->pc);
        /* 16-bit registers come a byte at a time, low byte first: the pitch is judged once CCA is whole (it is written after CCB) */
        if (a == 0x301187u || a == 0x301180u || a == 0x301184u) l27_sound_update(e);
    } else if (a - 0x301100u < 0x60u && (a & 0xF) == 6 && (v & 2)) {  /* T8F PRESER: the count starts again */
        L27_IO(a) &= (uint8_t)~0x02u;
        e->l27.t8f_acc[(a - 0x301100u) >> 4] = 0;
    } else if (a == L27_RTC_CNTL0) {
        if (v & 1) { e->l27.rtc_sec_frac = 0; e->l27.rtc_irq_frac = 0; }   /* RTCRST: the dividers restart */
        L27_IO(a) &= (uint8_t)~0x04u;                                       /* RTCADJ is done at once (not modelled) */
    } else if (a == L27_FPT_FLG || a == L27_FPT_POL || a == L27_FPT_MOD) {
        l27_pins_update(e);   /* a level-mode flag the handler cleared comes straight back while the key is held */
    }
    l27_itc_scan(e);
}

static uint32_t IRAM_ATTR l27_read32(Emu *e, uint32_t a)
{
    return (uint32_t)l27_read8(e, a) | ((uint32_t)l27_read8(e, a + 1) << 8) | ((uint32_t)l27_read8(e, a + 2) << 16) |
           ((uint32_t)l27_read8(e, a + 3) << 24);
}

static void IRAM_ATTR l27_write32(Emu *e, uint32_t a, uint32_t v)
{
    for (int i = 0; i < 4; i++) l27_write8(e, a + (uint32_t)i, (uint8_t)(v >> (8 * i)));
}

/* For the key rules in mixdraw.h: when a key last went down (0: none yet), and when the row of presses it belongs to began
 * (a row: each press within L27_KEY_ROW_CYC, 300 ms, of the one before). */
#define L27_KEY_ROW_CYC 9000000u
static uint64_t l27_key_cyc, l27_key_row_cyc;
static uint8_t l27_keys_raw;        /* the real keys; with the key hand-over on (mixdraw.h) the game gets them from there */
static int mixh_on(void);
static void mixh_tick(Emu *e);
static void IRAM_ATTR l27_buttons_give(Emu *e, uint8_t mask)   /* the keys the game sees */
{
    if ((mask & 7) == e->btn_mask) return;
    if ((mask & 7) & ~e->btn_mask) {
        if (!l27_key_cyc || e->cycles < l27_key_cyc || e->cycles - l27_key_cyc > L27_KEY_ROW_CYC) l27_key_row_cyc = e->cycles;
        l27_key_cyc = e->cycles;
    }
    e->btn_mask = mask & 7;
    l27_pins_update(e);
    l27_itc_scan(e);
}
static void IRAM_ATTR l27_buttons(Emu *e, uint8_t mask)
{
    l27_keys_raw = mask & 7;
    if (!mixh_on()) l27_buttons_give(e, mask);
}

/* ---- the calendar (BCD, 24-hour) ---- */
static uint8_t l27_bcd_inc(uint8_t v, uint8_t last)   /* 0xFF past `last` */
{
    v++;
    if ((v & 0xF) > 9) v = (uint8_t)((v & 0xF0) + 0x10);
    return v > last ? 0xFF : v;
}

static void IRAM_ATTR l27_count_second(Emu *e)
{
    static const uint8_t days[13] = {0, 0x31, 0x28, 0x31, 0x30, 0x31, 0x30, 0x31, 0x31, 0x30, 0x31, 0x30, 0x31};
    const uint32_t r = L27_RTC_SEC;
    e->rtc_seconds_counted++;
    uint8_t v = l27_bcd_inc(L27_IO(r), 0x59);
    L27_IO(r) = v == 0xFF ? 0 : v;
    if (v != 0xFF) return;
    v = l27_bcd_inc(L27_IO(r + 1), 0x59);
    L27_IO(r + 1) = v == 0xFF ? 0 : v;
    if (v != 0xFF) return;
    v = l27_bcd_inc(L27_IO(r + 2) & 0x3F, 0x23);
    L27_IO(r + 2) = v == 0xFF ? 0 : v;
    if (v != 0xFF) return;
    L27_IO(r + 6) = (uint8_t)((L27_IO(r + 6) + 1) % 7);
    const uint8_t mon = L27_IO(r + 4);
    const int m = ((mon >> 4) & 1) * 10 + (mon & 0xF);
    uint8_t last = (m >= 1 && m <= 12) ? days[m] : 0x31;
    if (m == 2 && (((L27_IO(r + 5) >> 4) * 10 + (L27_IO(r + 5) & 0xF)) % 4) == 0) last = 0x29;
    v = l27_bcd_inc(L27_IO(r + 3), last);
    L27_IO(r + 3) = v == 0xFF ? 1 : v;
    if (v != 0xFF) return;
    v = l27_bcd_inc(L27_IO(r + 4), 0x12);
    L27_IO(r + 4) = v == 0xFF ? 1 : v;
    if (v != 0xFF) return;
    v = l27_bcd_inc(L27_IO(r + 5), 0x99);
    L27_IO(r + 5) = v == 0xFF ? 0 : v;
}

/* As the P's rtc_tick (periph.h): emulated time moves on here, the calendar follows the board's wall clock when the sketch
 * set rtc_wall_us, and the cyclic interrupt stays on emulated time. */
static void IRAM_ATTR l27_rtc_tick(Emu *e, uint32_t cycles)
{
    const double secs = (double)cycles / e->dev.osc3_hz;
    const double was = e->emu_secs;
    e->emu_secs += secs;
    if ((double)(long long)was != (double)(long long)e->emu_secs) fflush(stderr);
    double cal = e->rtc_mult > 1 ? secs * e->rtc_mult : secs;
    if (rtc_wall_us) {
        cal = 0;
        if ((++rtc_wall_n & 15) == 0) {
            const uint64_t w = rtc_wall_us();
            if (rtc_wall_last && w > rtc_wall_last) { double d = (double)(w - rtc_wall_last) * 1e-6; cal = d > 86400.0 ? 86400.0 : d; if (e->rtc_mult > 1) cal *= e->rtc_mult; }
            rtc_wall_last = w;
        }
    }
    if (L27_IO(L27_RTC_CNTL0) & 2) return;                  /* RTCSTP: the divider is stopped */
    e->l27.rtc_sec_frac += cal;
    if (!(L27_IO(L27_RTC_CNTL1) & 1))                       /* RTCHLD: the counters wait (and catch up after) */
        while (e->l27.rtc_sec_frac >= 1.0) { e->l27.rtc_sec_frac -= 1.0; l27_count_second(e); }
    /* RTCT: 1/64 s, 1 s, 1 min, 1 h, 1/512, 1/256, 1/128 s */
    static const double period[8] = {1.0 / 64, 1.0, 60.0, 3600.0, 1.0 / 512, 1.0 / 256, 1.0 / 128, 0};
    const double p = period[(L27_IO(L27_RTC_MODE) >> 2) & 7];
    if (p <= 0) return;
    e->l27.rtc_irq_frac += secs;
    if (e->l27.rtc_irq_frac >= p) {
        e->l27.rtc_irq_frac -= p;
        if (e->l27.rtc_irq_frac >= p) e->l27.rtc_irq_frac = 0;   /* a long jump: one interrupt, not a burst */
        L27_IO(L27_RTC_FLG) |= 1;
    }
}

static void IRAM_ATTR l27_tick(Emu *e, uint32_t cycles)
{
    if (mixh_on()) mixh_tick(e);
    l27_rtc_tick(e, cycles);
    if (l27u.r != l27u.w) {                       /* UART: the next queued byte into the receive buffer */
        l27u.acc += cycles;
        if (l27u.quick && (L27_IO(L27_UART_CTL) & 1)) {
            l27u.acc = 0;
            if (l27u.n < 2) { l27_uart_refill(); l27_itc_scan(e); }
        } else if (l27u.acc >= L27_UART_BYTE_CYC) {
            l27u.acc = 0;
            if (!(L27_IO(L27_UART_CTL) & 1)) {
                l27u.r = (uint16_t)((l27u.r + 1) % L27_UART_QN);              /* not listening: the byte is lost */
            } else if (l27u.n < 2) {
                l27u.buf[l27u.n++] = l27u.q[l27u.r]; l27u.r = (uint16_t)((l27u.r + 1) % L27_UART_QN);
            } else {
                l27u.err |= 0x10u; l27u.r = (uint16_t)((l27u.r + 1) % L27_UART_QN);   /* overrun */
            }
            l27_itc_scan(e);
        }
    } else l27u.acc = L27_UART_BYTE_CYC;          /* the first byte of a burst goes in at once */
    /* T8F: underflows every (TR + 1) count clocks; the counter reads the count left */
    for (int ch = 0; ch < 6; ch++) {
        const uint32_t b = L27_T8F(ch);
        uint8_t ctl = L27_IO(b + 6);
        if (!(ctl & 1)) continue;
        const uint32_t shift = (L27_IO(b) & 0xF) + L27_T8F_SHIFT, period = ((uint32_t)L27_IO(b + 2) + 1) << shift;
        uint32_t acc = e->l27.t8f_acc[ch] + cycles;
        if (acc >= period) {
            acc %= period;
            L27_IO(b + 8) |= 1;
            if (ctl & 0x10) { L27_IO(b + 6) = (uint8_t)(ctl & ~1u); acc = 0; }   /* one-shot */
        }
        e->l27.t8f_acc[ch] = acc;
        L27_IO(b + 4) = (uint8_t)(L27_IO(b + 2) - (acc >> shift));
    }
    /* T16A6: counts up at 30 MHz / 2^CLKS; compare A when the count passes CCA, compare B and back to 0 past CCB */
    for (int ch = 0; ch < 4; ch++) {
        const uint32_t b = L27_T16(ch);
        if (!(L27_IO(b) & 1)) continue;
        const uint32_t clks = L27_IO(b + 1) & 0xF;
        uint32_t acc = e->l27.t16_acc[ch] + cycles, ticks = acc >> clks;
        e->l27.t16_acc[ch] = acc - (ticks << clks);
        if (!ticks) continue;
        const uint32_t ccb = L27_IO(b + 8) | ((uint32_t)L27_IO(b + 9) << 8), cca = L27_IO(b + 6) | ((uint32_t)L27_IO(b + 7) << 8);
        const uint32_t tc = L27_IO(b + 2) | ((uint32_t)L27_IO(b + 3) << 8), per = ccb + 1;
        uint32_t nt = tc + ticks;
        uint8_t fl = 0;
        if (tc < cca + 1 && nt >= cca + 1) fl |= 1;
        if (nt >= per) {
            fl |= (uint8_t)(2 | (cca < per ? 1 : 0));
            nt %= per;
            if (L27_IO(b) & 4) L27_IO(b) &= (uint8_t)~1u;   /* TMMD: one-shot */
        }
        L27_IO(b + 2) = (uint8_t)nt; L27_IO(b + 3) = (uint8_t)(nt >> 8);
        L27_IO(b + 0xC) |= fl;
    }
    /* ADC10: a conversion runs while it is enabled and started, and its result waits until the flag is cleared */
    if ((L27_IO(L27_ADC_CTL) & 3) != 3) e->l27.adc_acc = 0;
    else if (!(L27_IO(L27_ADC_FLG) & 2) && (e->l27.adc_acc += cycles) >= L27_ADC_CYCLES) {
        e->l27.adc_acc = 0;
        L27_IO(L27_ADC_DATA) = (uint8_t)L27_ADC_LEVEL;
        L27_IO(L27_ADC_DATA + 1) = (uint8_t)(L27_ADC_LEVEL >> 8);
        L27_IO(L27_ADC_FLG) |= 2;
    }
    l27_itc_scan(e);
}

/* The halted chip: how many cycles may pass before the next peripheral tick. The m!x runs at 30 MHz awake and asleep, so the
 * usual tick of 1024 cycles is 29,300 ticks a second with the processor stopped and every timer off: a quarter of the board's
 * time, and no power-saving sleep at all (measured 14 December: 0 light sleeps in 40 s, 240 MHz, 39% busy). Nothing can happen
 * between two ticks but what is worked out here, so the stopped chip goes straight to the tick the old loop would have seen the
 * next event in: a running timer's compare or underflow, the clock's interrupt, the wake-up after slp. At most L27_HALT_TICKS
 * ticks at once (1/256 s): keys are looked at and the board's wall clock is read at each tick. `since` is what has passed since
 * the last tick. A byte on its way in or a conversion running: one tick at a time, as before. */
#define L27_HALT_TICKS 114u
static uint32_t IRAM_ATTR l27_halt_cycles(Emu *e, uint32_t tick, uint32_t since)
{
    if (e->pending_irq || e->wake_req || l27u.r != l27u.w || (L27_IO(L27_ADC_CTL) & 3) == 3) return tick;
    uint64_t next = (uint64_t)tick * L27_HALT_TICKS;      /* counted from the last tick, as the timers' own counts are */
    for (int ch = 0; ch < 6; ch++) {
        const uint32_t b = L27_T8F(ch);
        if (!(L27_IO(b + 6) & 1)) continue;
        const uint64_t period = (uint64_t)((uint32_t)L27_IO(b + 2) + 1) << ((L27_IO(b) & 0xF) + L27_T8F_SHIFT);
        const uint64_t left = period > e->l27.t8f_acc[ch] ? period - e->l27.t8f_acc[ch] : 1;
        if (left < next) next = left;
    }
    for (int ch = 0; ch < 4; ch++) {
        const uint32_t b = L27_T16(ch);
        if (!(L27_IO(b) & 1)) continue;
        const uint32_t clks = L27_IO(b + 1) & 0xF;
        const uint32_t ccb = L27_IO(b + 8) | ((uint32_t)L27_IO(b + 9) << 8), cca = L27_IO(b + 6) | ((uint32_t)L27_IO(b + 7) << 8);
        const uint32_t tc = L27_IO(b + 2) | ((uint32_t)L27_IO(b + 3) << 8);
        uint32_t ticks = ccb + 1 > tc ? ccb + 1 - tc : 1;
        if (tc < cca + 1 && cca + 1 - tc < ticks) ticks = cca + 1 - tc;
        const uint64_t all = (uint64_t)ticks << clks;
        const uint64_t left = all > e->l27.t16_acc[ch] ? all - e->l27.t16_acc[ch] : 1;
        if (left < next) next = left;
    }
    if (!(L27_IO(L27_RTC_CNTL0) & 2)) {
        static const double period[8] = {1.0 / 64, 1.0, 60.0, 3600.0, 1.0 / 512, 1.0 / 256, 1.0 / 128, 0};
        const double p = period[(L27_IO(L27_RTC_MODE) >> 2) & 7];
        if (p > 0) {
            const double left = (p - e->l27.rtc_irq_frac) * e->dev.osc3_hz;
            if (left < (double)next) next = left > 1 ? (uint64_t)left : 1;
        }
    }
    if (!e->halt_hard) {
        const uint64_t at = e->wake_at > e->last_tick ? e->wake_at - e->last_tick : 1;
        if (at < next) next = at;
    }
    next = (next + tick - 1) / tick * tick;               /* the tick the event shows up in */
    return next > (uint64_t)since + tick ? (uint32_t)(next - since) : tick;
}

/* Power on (or the reset button) as an m!x: the chip's own reset values for what the firmware reads before writing. The RAM
 * is kept, as a reset keeps it (the board presses reset on a resumed game after a ROM switch). */
static void l27_begin(Emu *e)
{
    memset(&e->l27, 0, offsetof(L27State, iram));
    e->l27.on = 1;
    e->l27.pins = 0x0F;
    L27_IO(L27_FPT_POL) = 0x0F;
    L27_IO(L27_FPT_MOD) = 0x0F;
    L27_IO(L27_RTC_CNTL0) = 0x10;   /* 24-hour */
    L27_IO(L27_RTC_SEC + 3) = 1;    /* 2000-01-01 until the board's time is set */
    L27_IO(L27_RTC_SEC + 4) = 1;
}
