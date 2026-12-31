/* The Meets / On infrared link between two devices: the bytes of the game's infrared port (meets_core.h, "the infrared port")
 * packed into the 16-byte records the board-to-board radio carries (app/link.cpp: in order, acknowledged, repeats dropped).
 *
 * A record: {MEETS_IRPIPE_MARK, n, n bytes, padding}. The game sends a few bytes a tick (12 on the toy, 24 on a device), so a record
 * is closed after every tick of a link (meets_irpipe_flush, from app/meets_link.cpp) and nothing waits longer. Coming in, the bytes go
 * to the core as its small receive buffer has room (meets_irpipe_feed); the rest stays in the radio's queue.
 * Plain C, no board code: the PC test of two games (logs/meets_link_1227/pair.c) uses the same file. */
#ifndef MEETS_IRPIPE_H
#define MEETS_IRPIPE_H
#include <stdint.h>
#include <string.h>

#include "meets_core.h"

#define MEETS_IRPIPE_RECORD 16
#define MEETS_IRPIPE_BYTES  14
#define MEETS_IRPIPE_MARK   0x4D

typedef struct MeetsIrPipe {
    void (*send)(void *user, const uint8_t *record);    /* a full record for the other device */
    int  (*recv)(void *user, uint8_t *record);          /* the next record from it; 0 = none */
    void *user;
    uint8_t out[MEETS_IRPIPE_BYTES], out_n;             /* what the game sent since the last record */
    uint8_t in[MEETS_IRPIPE_BYTES], in_n, in_at;        /* the record being handed to the game */
    uint32_t records_out, records_in, records_odd;      /* records_odd: records that were not ours (another kind of game nearby) */
} MeetsIrPipe;

static inline void meets_irpipe_reset(MeetsIrPipe *p) { p->out_n = p->in_n = p->in_at = 0; }

static inline void meets_irpipe_flush(MeetsIrPipe *p)
{
    if (!p->out_n) return;
    uint8_t record[MEETS_IRPIPE_RECORD] = {MEETS_IRPIPE_MARK, p->out_n};
    memcpy(record + 2, p->out, p->out_n);
    p->out_n = 0; p->records_out++;
    if (p->send) p->send(p->user, record);
}
static inline void meets_irpipe_put(MeetsIrPipe *p, uint8_t b)
{
    p->out[p->out_n++] = b;
    if (p->out_n == MEETS_IRPIPE_BYTES) meets_irpipe_flush(p);
}
/* Hands the core what has arrived, as far as its receive buffer takes it. */
static inline void meets_irpipe_feed(MeetsIrPipe *p, MeetsCore *c)
{
    for (;;) {
        while (p->in_at < p->in_n && meets_ir_room(c) > 0) meets_ir_receive(c, p->in[p->in_at++]);
        if (p->in_at < p->in_n) return;                 /* the core is full: the rest with the next pass */
        uint8_t record[MEETS_IRPIPE_RECORD];
        if (!p->recv || !p->recv(p->user, record)) return;
        p->in_n = p->in_at = 0;
        if (record[0] != MEETS_IRPIPE_MARK || record[1] > MEETS_IRPIPE_BYTES) { p->records_odd++; continue; }
        p->in_n = record[1]; memcpy(p->in, record + 2, p->in_n); p->records_in++;
    }
}
#endif
