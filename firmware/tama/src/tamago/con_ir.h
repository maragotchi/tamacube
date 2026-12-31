/* The infrared port of the Connection v3 and the Uratama, at the level of whole bytes. The game makes the signal itself by switching a port
 * pin: a message is a long burst of 38 kHz pulses, a pause, then bits (a short burst and a pause, a long pause for a 1), low bit first, and
 * a closing burst. The timing is BrickEmuPy's peripherals/CON_V3_IR.py (github.com/azya52/BrickEmuPy, CC0).
 * conir_pin turns the pulses into marks (a message starts, a byte, the message is over) in the queue `out`; marks from the other toy go into
 * `in`, and conir_level plays them to the game's receiver pin with the timing above. Bytes rather than edges cross between two devices, so
 * neither the radio's delay nor a device that runs a little unevenly changes the signal the game sees.
 * All times are in the toys' 4 MHz master clock. The state is the caller's and is not part of a saved game. */
#ifndef CON_IR_H
#define CON_IR_H
#include <stdint.h>
#include <string.h>

#define CONIR_QUEUE 256u            /* marks; a power of two */
#define CONIR_START 0x100u          /* a message begins (its long burst has been going for a while) */
#define CONIR_END   0x101u          /* no pulse for longer than any pause inside a message */

enum { CONIR_AGC_BURST = 38232, CONIR_AGC_PAUSE = 9908, CONIR_BIT_BURST = 1768, CONIR_PAUSE_0 = 3088, CONIR_PAUSE_1 = 5508, CONIR_LAST_BURST = 4680,
       CONIR_PULSE_MAX = 400,       /* pulses of one burst are 104 apart */
       CONIR_SILENCE = 24000,       /* the message is over */
       CONIR_AHEAD = 2,             /* marks that are here before a message is played on: 20 ms in hand (a byte takes 10 to 15) */
       CONIR_LISTEN = 440000,       /* 110 ms after its message the game surely listens again; no toy answers sooner than 134 */
       CONIR_ANSWER_MS = 500 };     /* real time a toy stands still for the answer to its message (conir_hold) */

typedef struct { uint16_t q[CONIR_QUEUE]; uint32_t w, r, lost; } ConIrQueue;
typedef struct ConIr {
    ConIrQueue out, in;
    /* what the game sends */
    uint64_t rise; uint32_t burst; uint8_t pin, sending, byte, bits;
    /* what the game hears: the receiver's output is low during a burst */
    uint8_t phase, heard, heard_bits, level; uint64_t until; uint32_t dry;
    /* conir_hold */
    uint8_t asked, holding; uint32_t hold_ms, holds;
    /* counters */
    uint32_t tx_bytes, rx_bytes, reads; uint64_t last_read;
} ConIr;

static inline uint32_t conir_count(const ConIrQueue *q) { return q->w - q->r; }
static inline void conir_push(ConIrQueue *q, uint16_t v) { if (conir_count(q) < CONIR_QUEUE) q->q[q->w++ & (CONIR_QUEUE - 1)] = v; else q->lost++; }
static inline int conir_pop(ConIrQueue *q) { return conir_count(q) ? q->q[q->r++ & (CONIR_QUEUE - 1)] : -1; }
static inline void conir_reset(ConIr *c) { memset(c, 0, sizeof *c); c->level = 1; }

static inline void conir_pin(ConIr *c, uint64_t now, int pin) {
    pin = pin != 0;
    if (pin == c->pin) return;
    c->pin = (uint8_t)pin;
    if (!pin) return;
    const uint64_t gap = now - c->rise;
    c->rise = now;
    if (gap < CONIR_PULSE_MAX) {
        c->burst += (uint32_t)gap;
        if (!c->sending && c->burst > CONIR_AGC_BURST / 2) { c->sending = 1; conir_push(&c->out, CONIR_START); }
        return;
    }
    if (c->burst >= CONIR_LAST_BURST) c->bits = 0;                    /* that was the opening burst: the bits begin */
    else if (c->sending) {
        c->byte = (uint8_t)(c->byte >> 1 | (gap > (CONIR_PAUSE_0 + CONIR_PAUSE_1) / 2 ? 0x80 : 0));
        if (++c->bits == 8) { c->bits = 0; c->tx_bytes++; conir_push(&c->out, c->byte); }
    }
    c->burst = 0;
}

enum { CONIR_IDLE, CONIR_P_AGC, CONIR_P_AGC_PAUSE, CONIR_P_BIT, CONIR_P_PAUSE, CONIR_P_LAST };
static inline int conir_ready(const ConIr *c) {                       /* a message, and enough of it, waits */
    const uint32_t n = conir_count(&c->in);
    for (uint32_t i = 0; i < n; i++) if (c->in.q[(c->in.r + i) & (CONIR_QUEUE - 1)] == CONIR_END) return 1;
    return n > CONIR_AHEAD;
}
static inline void conir_next_byte(ConIr *c) {
    const int v = conir_pop(&c->in);
    if (v >= 0 && v < 0x100) { c->heard = (uint8_t)v; c->heard_bits = 8; c->rx_bytes++; c->phase = CONIR_P_BIT; c->level = 0; c->until += CONIR_BIT_BURST; return; }
    if (v < 0) c->dry++;                                             /* the rest came too late: this message ends here */
    c->phase = CONIR_P_LAST; c->level = 0; c->until += CONIR_LAST_BURST;
}
/* Call often (every pass of the caller's loop as well): it also notices the end of a message the game sent. */
static inline int conir_level(ConIr *c, uint64_t now) {
    if (c->sending && now > c->rise + CONIR_SILENCE) { c->sending = 0; c->burst = 0; c->asked = 1; conir_push(&c->out, CONIR_END); }
    for (;;) {
        if (c->phase == CONIR_IDLE) {
            while (conir_count(&c->in) && c->in.q[c->in.r & (CONIR_QUEUE - 1)] != CONIR_START) c->in.r++;   /* what is left of a broken message */
            if (!conir_ready(c) || (c->asked && now < c->rise + CONIR_LISTEN)) return c->level;
            c->in.r++;
            c->phase = CONIR_P_AGC; c->level = 0; c->until = now + CONIR_AGC_BURST;
        }
        if (now < c->until) return c->level;
        switch (c->phase) {
        case CONIR_P_AGC: c->phase = CONIR_P_AGC_PAUSE; c->level = 1; c->until += CONIR_AGC_PAUSE; break;
        case CONIR_P_AGC_PAUSE: conir_next_byte(c); break;
        case CONIR_P_BIT: c->phase = CONIR_P_PAUSE; c->level = 1; c->until += (c->heard & 1) ? CONIR_PAUSE_1 : CONIR_PAUSE_0; c->heard >>= 1; c->heard_bits--; break;
        case CONIR_P_PAUSE: if (c->heard_bits) { c->phase = CONIR_P_BIT; c->level = 0; c->until += CONIR_BIT_BURST; } else conir_next_byte(c); break;
        default: c->phase = CONIR_IDLE; c->level = 1; break;
        }
    }
}
/* Is the toy to stand still now? A Connection v3 repeats a message when no answer has begun 146 ms after it, and the other toy's answer comes
 * after 134: nothing is left for a radio. So a toy that sent a message runs on for 110 ms and then waits outside its own time for the answer,
 * and one that is hearing a message for the rest of it if that is late. `now`: the toy's time, `ms`: real time. Ask before each short run (up to 8 ms) of the toy, only while another toy is there. */
static inline int conir_hold(ConIr *c, uint64_t now, uint32_t ms) {
    int hold = 0;
    if (c->phase != CONIR_IDLE && c->phase != CONIR_P_LAST) hold = !conir_ready(c);
    else if (c->asked && now > c->rise + CONIR_LISTEN) { hold = !conir_ready(c); if (!hold) c->asked = 0; }
    if (hold && !c->holding) { c->hold_ms = ms; c->holds++; }
    if (hold && ms - c->hold_ms >= CONIR_ANSWER_MS) { c->asked = 0; return 0; }   /* it does not come: the game's own time-out follows */
    c->holding = (uint8_t)hold;
    return hold;
}
static inline int conir_read(ConIr *c, uint64_t now) { c->reads++; c->last_read = now; return conir_level(c, now); }
#endif
