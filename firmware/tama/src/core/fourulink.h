/* fourulink.h: the 4U's toy-to-toy link (GREETING, PLAY, EXCHANGE, PHOTO, PROPOSE) between two devices: when the radio is on.
 *
 * Two real 4Us touch: one player picks the entry in the connection menu and that toy searches, the other toy only has to be at its
 * home screen, where the first one's field wakes it. A device has no field to be woken by, and the game does nothing with its NFC
 * chip that would show it is waiting. So the radio is on
 *   - for 40 s from when the game's connection menu (the second icon) was last seen open: the player of the toy that is called
 *     opens it and presses nothing more (the game closes it after about 10 s, and the toy listens for about 36 s after a key);
 *   - for 10 s after a frame the game sends another toy: the searching side's calls;
 *   - and for 3 minutes after a frame of another toy arrived: PLAY and PHOTO connect a second time, after the game or the
 *     pictures (45 s and more with nothing on the air), and the toy that is called then shows TOUCH! and sends nothing.
 * The menu is told by three bytes of the game's RAM, found on the PC by opening each of the ten icons in turn on both versions
 * (2026-12-28): the number of the icon the cursor is on (2 here, and 2 already when the cursor only rests on it), and two that
 * are 4 and 1 in the open connection menu and 0 at home and in the nine other menus.
 * The device's side is app/fouru_link.cpp; the PC pair test (logs/dec_update_1227/fouru_link) uses this file as well. */
#pragma once
#include <string.h>
#include "emu.h"

typedef struct { uint16_t icon, four, one; } FouruMenuMarks;

static inline const FouruMenuMarks *fouru_menu_marks(const Emu *e)
{
    static const FouruMenuMarks plus = {0x3FD2, 0x0DF9, 0x0E84}, plain = {0x4026, 0x0F03, 0x0F8C};
    if (!e->dev.nfc_pn512) return 0;
    return !strcmp(e->dev.name, "4u") ? &plus : &plain;   /* "4u" is the 4U+ (core/device.c) */
}

static inline int fouru_menu_open(const Emu *e)
{
    const FouruMenuMarks *m = fouru_menu_marks(e);
    return m && e->a0ram[m->icon] == 2 && e->a0ram[m->four] == 4 && e->a0ram[m->one] == 1;
}

#define FOURU_LISTEN_MS  40000u
#define FOURU_TRAFFIC_MS 10000u
#define FOURU_LINKED_MS  180000u

typedef struct { uint32_t menu_ms, traffic_ms, heard_ms; uint8_t menu_seen, traffic_seen, heard_seen; } FouruGate;

static inline void fouru_gate_menu(FouruGate *g, uint32_t ms)    { g->menu_ms = ms; g->menu_seen = 1; }
static inline void fouru_gate_traffic(FouruGate *g, uint32_t ms) { g->traffic_ms = ms; g->traffic_seen = 1; }   /* the game sent a frame */
static inline void fouru_gate_heard(FouruGate *g, uint32_t ms)   { g->heard_ms = ms; g->heard_seen = 1; }       /* another toy's frame came */
static inline int fouru_gate_wanted(FouruGate *g, uint32_t ms)
{
    if (g->menu_seen && ms - g->menu_ms >= FOURU_LISTEN_MS) g->menu_seen = 0;
    if (g->traffic_seen && ms - g->traffic_ms >= FOURU_TRAFFIC_MS) g->traffic_seen = 0;
    if (g->heard_seen && ms - g->heard_ms >= FOURU_LINKED_MS) g->heard_seen = 0;
    return g->menu_seen || g->traffic_seen || g->heard_seen;
}

/* A frame travels in the radio's 16-byte records: {FOURU_RECORD, pieces of 14 bytes at most}. The second byte: how many bytes of
 * the frame this record holds, bit 6 on a frame's first record, bit 7 on its last. */
#define FOURU_RECORD       0x4E
#define FOURU_RECORD_BYTES 14
#define FOURU_FRAME_MAX    80          /* the chip's FIFO holds 64 */

static inline int fouru_frame_records(const uint8_t *frame, int len, uint8_t *records)   /* room for 6 records; returns how many */
{
    int n = 0;
    if (len <= 0 || len > FOURU_FRAME_MAX) return 0;
    for (int at = 0; at < len; n++) {
        int k = len - at < FOURU_RECORD_BYTES ? len - at : FOURU_RECORD_BYTES;
        uint8_t *r = records + 16 * n;
        memset(r, 0, 16);
        r[0] = FOURU_RECORD;
        r[1] = (uint8_t)(k | (at ? 0 : 0x40) | (at + k == len ? 0x80 : 0));
        memcpy(r + 2, frame + at, (size_t)k);
        at += k;
    }
    return n;
}

typedef struct { uint8_t frame[FOURU_FRAME_MAX]; int n; uint8_t open; } FouruJoin;

/* One record in. Returns the frame's length once its last record is here (the frame is in j->frame), 0 otherwise, -1 for a record
 * that is not of this link or does not fit what came before. */
static inline int fouru_frame_join(FouruJoin *j, const uint8_t *record)
{
    const int k = record[1] & 0x0F;
    if (record[0] != FOURU_RECORD || !k || k > FOURU_RECORD_BYTES) return -1;
    if (record[1] & 0x40) { j->n = 0; j->open = 1; }
    if (!j->open || j->n + k > FOURU_FRAME_MAX) { j->open = 0; return -1; }
    memcpy(j->frame + j->n, record + 2, (size_t)k);
    j->n += k;
    if (!(record[1] & 0x80)) return 0;
    j->open = 0;
    return j->n;
}
