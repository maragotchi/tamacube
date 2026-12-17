/* Generic idle-loop detector for the iD L firmware's polling loops.
 *
 * The firmware often waits for an interrupt-driven flag in a loop of a few hundred instructions
 * (menus, countdowns). Interpreting that at 100% CPU is far too slow on the ESP32, but a pass
 * through such a loop changes nothing: if the same point in the code is reached twice with identical
 * registers and RAM, with no hardware register written, and nothing read except the key port, then
 * only an interrupt or a key change can alter the outcome. The emulator then advances whole ticks
 * (timers, RTC, key scan keep running) without executing instructions until one of those happens.
 *
 * Use: call idle_tick() at every periph tick, idle_visit() when pc == idle_cand_pc and
 * idle_cand_armed, and skip instruction execution while idle_mode is set.
 */
#ifndef IDLE_H
#define IDLE_H

#include "emu.h"

#define IDLE_KEYPORT 0x300380u
#define IDLE_KEYPORT_MIX 0x300302u        /* the m!x (S1C33L27): its keys are P1 bits 2-4, read a byte at a time */
/* the key port this chip's game polls, and its value */
static inline uint32_t idle_keyport(const Emu *e) { return e->l27.on ? IDLE_KEYPORT_MIX : IDLE_KEYPORT; }
static inline uint32_t idle_keys(Emu *e) { return e->l27.on ? mem_read8(e, IDLE_KEYPORT_MIX) : mem_read32(e, IDLE_KEYPORT); }
#define IDLE_OTHER_VISITS 16      /* visits with other registers before a candidate is given up (the maze's inner loop has 8 rounds) */

typedef struct IdleDet {
    uint32_t cand_pc, cand_hash, key;
    uint32_t cand_regs;                   /* the registers' part of the state at the first visit (idle_regs) */
    uint8_t  other;                       /* how often the candidate came up again with other registers (an inner loop, or busy code) */
    uint64_t cand_cyc;
    uint8_t  armed, seen, mode;
    uint8_t  wait, ticks_armed, misses;   /* misses: candidates in a row that were not idle (each costs two 64 KB hashes) */
    uint32_t visits, hits, ticks_idle;
    uint8_t  watch_n;                     /* the m!x: hardware bytes the loop reads, and what they held (see idle_visit) */
    uint32_t watch[16], watch_val[16];
    uint8_t  again;                       /* the m!x: idling was just broken off, the same loop is being tried again (idle_tick) */
} IdleDet;
#define IDLE_AGAIN_TICKS 32       /* how long the loop may stay away (in its interrupt handler) before that is given up */

/* The m!x's games wait for their next frame in a loop that looks at more than the keys on every pass: Sanrio's catching game
 * reads P1 (keys), P3 and two bytes of a timer's control registers, 97 instructions 46,000 times a second and never asleep, and
 * the board fell to a tenth of real time interpreting it ("its running extremely slow and is not playable", the user,
 * 14 December). A pass that reads hardware still changes nothing as long as what it reads stays the same. So on the m!x the
 * bytes a loop reads are remembered with their values (mem.h notes the very bytes there), and idling ends when one of them
 * reads differently, as it does for a key. The m!x's registers read without side effects, but for the serial receive byte. */
#define IDLE_MIX_UART_RXD 0x300E12u
static inline uint32_t idle_watch_read(Emu *e, uint32_t w)
{
    return (w & 0x80000000u) ? mem_read32(e, w & 0x7FFFFFFFu) : mem_read8(e, w);
}
static inline int idle_watch_ok(const Emu *e)
{
    if (e->io_rd_n == 255) return 0;
    for (uint32_t i = 0; i < e->io_rd_n; i++) {
        const uint32_t w = e->io_rd[i], a = w & 0x7FFFFFFFu;
        if (a == IDLE_MIX_UART_RXD || ((w & 0x80000000u) && IDLE_MIX_UART_RXD - a < 4)) return 0;
    }
    return 1;
}

/* The registers, the flags and the counts of hardware writes: the part of the state that is cheap to look at. */
static inline uint32_t idle_regs(Emu *e)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 16; i++) h = (h ^ e->r[i]) * 16777619u;
    h = (h ^ e->sp) * 16777619u; h = (h ^ e->alr) * 16777619u; h = (h ^ e->ahr) * 16777619u;
    h = (h ^ (uint32_t)(e->f_n | (e->f_z << 1) | (e->f_v << 2) | (e->f_c << 3) | (e->f_ie << 4) | (e->il << 8))) * 16777619u;
    h = (h ^ (uint32_t)(e->lcd_writes + e->io_writes)) * 16777619u;
    return h;
}

static inline uint32_t idle_hash(Emu *e)
{
    uint32_t h = 2166136261u;
    const uint32_t *p = (const uint32_t *)e->a0ram;
    for (int i = 0; i < 0x8000 / 4; i++) h = (h ^ p[i]) * 16777619u;
    p = (const uint32_t *)e->dstram;
    for (int i = 0; i < 0x1000 / 4; i++) h = (h ^ p[i]) * 16777619u;
    p = (const uint32_t *)e->ivram;
    for (int i = 0; i < 0x3000 / 4; i++) h = (h ^ p[i]) * 16777619u;
    if (e->l27.on) {                          /* the m!x: its chip's own RAM too (2026-12-13) */
        p = (const uint32_t *)e->l27.iram;
        for (int i = 0; i < (int)(sizeof e->l27.iram / 4); i++) h = (h ^ p[i]) * 16777619u;
    }
    for (int i = 0; i < 16; i++) h = (h ^ e->r[i]) * 16777619u;
    h = (h ^ e->sp) * 16777619u; h = (h ^ e->alr) * 16777619u; h = (h ^ e->ahr) * 16777619u;
    h = (h ^ (uint32_t)(e->f_n | (e->f_z << 1) | (e->f_v << 2) | (e->f_c << 3) | (e->f_ie << 4) | (e->il << 8))) * 16777619u;
    h = (h ^ (uint32_t)(e->lcd_writes + e->io_writes)) * 16777619u;
    return h;
}

static inline void idle_disarm(Emu *e, IdleDet *d, int wait)
{
    d->armed = 0; d->seen = 0; d->wait = (uint8_t)wait; e->io_rd_on = 0; d->again = 0;
}

/* pc reached the candidate point */
static inline void idle_visit(Emu *e, IdleDet *d)
{
    if (e->hle_stalled) return;               /* waiting out a native renderer's time: pc stands still but this is not a loop */
    if (e->pending_irq && e->f_ie) {
        if (d->again) { d->seen = 0; d->ticks_armed = 0; e->io_rd_on = 0; return; }   /* the handler first, then this loop again */
        idle_disarm(e, d, 0); return;
    }
    if (!d->seen) {
        d->visits++;
        d->cand_hash = idle_hash(e); d->cand_regs = idle_regs(e); d->cand_cyc = e->cycles; d->seen = 1; d->other = 0;
        e->io_rd_n = 0; e->io_rd_on = 1;
        return;
    }
    /* The candidate is wherever a tick found the CPU, and that is often inside a small inner loop of the polling loop (the iD L 15th's
     * maze game: eight rounds of an item test in every round of its main loop, 58 % of its instructions). There the same place comes
     * up again within the round with other registers, and comparing that visit called the loop "not idle": the game then ran free for
     * the back-off below, 1 to 7 ms at a time, and the board could not keep up (0.6 of real time, 30 November). Only a visit with the
     * first visit's registers can be the same state, so the others are let go by; they cost no hash. IDLE_OTHER_VISITS of them in a
     * row and the place is busy code, not an inner loop of an idle one: the miss it always was, without waiting for the ticks to
     * run out (the 4U's menus lost a little idling to that wait). */
    if (idle_regs(e) != d->cand_regs) {
        if (++d->other >= IDLE_OTHER_VISITS) {
            if (d->misses < 4) d->misses++;
            idle_disarm(e, d, 8 << d->misses);
        }
        return;
    }
    uint32_t h = idle_hash(e);
    d->visits++;
    int quiet = e->f_ie && (e->io_rd_n == 0 || (e->io_rd_n == 1 && e->io_rd[0] == idle_keyport(e)) || (e->l27.on && idle_watch_ok(e)));
    if (h == d->cand_hash && quiet) {
        d->hits++;
        d->mode = 1; d->key = idle_keys(e); d->misses = 0;
        idle_disarm(e, d, 0);
        d->watch_n = 0;
        if (e->l27.on)
            for (uint32_t i = 0; i < e->io_rd_n && i < 16; i++) { d->watch[i] = e->io_rd[i]; d->watch_val[i] = idle_watch_read(e, e->io_rd[i]); d->watch_n++; }
    } else {                                  /* not idle: back off before sampling again, longer each time. A long busy loop (the iD L
                                               * 15th's 64 KB flash rewrites) otherwise had the hashes take most of the time: a freeze of seconds */
        if (d->misses < 4) d->misses++;      /* up to 128 ticks: wait is a byte */
        idle_disarm(e, d, 8 << d->misses);
    }
}

/* every periph tick; returns nothing. Handles arming and leaving idle mode. */
static inline void idle_tick(Emu *e, IdleDet *d)
{
    if (d->mode) {
        d->ticks_idle++;
        if ((e->pending_irq && e->f_ie) || idle_keys(e) != d->key) {
            d->mode = 0; d->wait = 0;
        }
        for (uint32_t i = 0; d->mode && i < d->watch_n; i++)
            if (idle_watch_read(e, d->watch[i]) != d->watch_val[i]) { d->mode = 0; d->wait = 0; }
        /* The m!x: the loop that was idling is tried again at once, at the same place. Without this the next candidate was
         * wherever the tick fell, which is the interrupt handler: four ticks to give that up, eight of back-off, then the
         * loop, 0.5 ms of it at full speed after every interrupt. While a note plays the m!x is interrupted 128 times a
         * second, and Sanrio's catching game then interpreted 2,200-5,700 instructions and took three RAM hashes every
         * 10 ms: more than the board can do, so its notes came out stretched (the user, 15 December). */
        if (!d->mode && e->l27.on) { d->armed = 1; d->seen = 0; d->ticks_armed = 0; d->again = 1; }
        return;
    }
    if (d->armed) {                           /* candidate not revisited quickly enough: give up */
        if (++d->ticks_armed > (d->again ? IDLE_AGAIN_TICKS : 3)) {
            if (d->seen && d->other) {        /* it kept coming up, never in the first visit's state: a miss, with its back-off (before the
                                               * registers were looked at first, its second visit was that miss) */
                if (d->misses < 4) d->misses++;
                idle_disarm(e, d, 8 << d->misses);
            } else {
                idle_disarm(e, d, 8);
            }
        }
        return;
    }
    if (d->wait) { d->wait--; return; }
    if (e->halted) return;
    d->cand_pc = e->pc; d->armed = 1; d->seen = 0; d->ticks_armed = 0;
}

#endif
