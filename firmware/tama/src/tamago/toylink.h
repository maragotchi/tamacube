/* What goes over the radio between two devices that run a Connection v3, a Uratama, a Tama-Go or a Friends: 16-byte records (app/link.h)
 *   {C5, family, flags | count, up to 13 bytes}      flag 80: a message begins with this record, 40: it ends with it
 * The v3 and the Uratama send their messages byte by byte as the game flashes them (con_ir.h), the Tama-Go packets of 32 bytes, the Friends
 * bytes. Plain C with no device code in it: the PC test (logs/classic_link_1228) runs it too. */
#ifndef TOYLINK_H
#define TOYLINK_H
#include "con_ir.h"

#define TOYLINK_RECORD 16
#define TOYLINK_BYTES  13
#define TOYLINK_BEGIN  0x80u
#define TOYLINK_END    0x40u

static inline void toylink_make(uint8_t *rec, uint8_t family, uint8_t flags, const uint8_t *bytes, int n) {
    memset(rec, 0, TOYLINK_RECORD);
    rec[0] = 0xC5; rec[1] = family; rec[2] = (uint8_t)(flags | n);
    if (n) memcpy(rec + 3, bytes, (size_t)n);
}
/* the number of bytes in a record of this family, -1: not one */
static inline int toylink_count(const uint8_t *rec, uint8_t family) {
    const int n = rec[2] & 0x3F;
    return rec[0] == 0xC5 && rec[1] == family && n <= TOYLINK_BYTES ? n : -1;
}
/* what the game flashed since the last time, as one record; 0: nothing */
static inline int toylink_from_ir(ConIr *c, uint8_t family, uint8_t *rec) {
    uint8_t b[TOYLINK_BYTES], flags = 0; int n = 0;
    while (conir_count(&c->out)) {
        const uint16_t v = c->out.q[c->out.r & (CONIR_QUEUE - 1)];
        if (v == CONIR_START) { if (n || flags) break; flags = TOYLINK_BEGIN; }
        else if (v == CONIR_END) { flags |= TOYLINK_END; c->out.r++; break; }
        else { if (n == TOYLINK_BYTES) break; b[n++] = (uint8_t)v; }
        c->out.r++;
    }
    if (!n && !flags) return 0;
    toylink_make(rec, family, flags, b, n);
    return 1;
}
/* a record of the other toy, for this one's receiver; 0: not one */
static inline int toylink_to_ir(ConIr *c, uint8_t family, const uint8_t *rec) {
    const int n = toylink_count(rec, family);
    if (n < 0) return 0;
    if (rec[2] & TOYLINK_BEGIN) conir_push(&c->in, CONIR_START);
    for (int i = 0; i < n; i++) conir_push(&c->in, rec[3 + i]);
    if (rec[2] & TOYLINK_END) conir_push(&c->in, CONIR_END);
    return 1;
}
/* a whole message (the Tama-Go's packet, a run of the Friends' bytes) as records; returns how many */
static inline int toylink_split(uint8_t family, const uint8_t *bytes, int n, uint8_t *recs) {
    int k = 0;
    for (int at = 0; at < n; at += TOYLINK_BYTES, k++)
        toylink_make(recs + k * TOYLINK_RECORD, family, (uint8_t)((at ? 0 : TOYLINK_BEGIN) | (at + TOYLINK_BYTES >= n ? TOYLINK_END : 0)), bytes + at,
                     n - at < TOYLINK_BYTES ? n - at : TOYLINK_BYTES);
    return k;
}
typedef struct { uint8_t bytes[32], n, open; } ToyLinkJoin;
/* one record more: the length of the message when it is whole, 0: not yet, -1: not one of ours */
static inline int toylink_join(ToyLinkJoin *j, uint8_t family, const uint8_t *rec) {
    const int n = toylink_count(rec, family);
    if (n < 0) return -1;
    if (rec[2] & TOYLINK_BEGIN) { j->open = 1; j->n = 0; }
    if (!j->open || j->n + n > (int)sizeof j->bytes) { j->open = 0; return 0; }
    memcpy(j->bytes + j->n, rec + 3, (size_t)n); j->n = (uint8_t)(j->n + n);
    if (!(rec[2] & TOYLINK_END)) return 0;
    j->open = 0;
    return j->n;
}
#endif
