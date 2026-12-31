/* What the translated game code (smart_tr_N.c, written by tools/smart/tr_gen.py) and the interpreter agree on.
 * A translated function gets the stack pointer as a host pointer into the main RAM and the cycles left until somebody has to look at the clock; it returns the
 * address the game returned to, or 0 when it hands the machine back to the interpreter with everything stored (it may do that at once: then nothing has happened). */
#ifndef SMART_TRT_H
#define SMART_TRT_H
#include "unsp_core.h"
#include "smart_ram.h"
#ifdef SM_RAMSPLIT
#define TR_BASE ram_lo
#else
#define TR_BASE ram
#endif
#define TR_NOBP 0x7fff
#ifndef TR_TAB
#define TR_TAB
#endif
typedef uint32_t (*TrFn)(UnspCore *c, unsigned entry, uint16_t *sp, int left);
typedef struct { void *at; int16_t so, bp; } TrEntry;                      /* a way into the middle: the code, sp above the frame's lowest word, bp above sp (or TR_NOBP) */
typedef struct { uint16_t pc; uint8_t cs, flags; int16_t so, pend; } TrExit; /* a way out: where the game goes on, whether its flags matter, sp above the frame's lowest word, cycles not charged yet */
uint16_t *tr_mid(UnspCore *c, const TrEntry *e, uint16_t *sp);
uint32_t tr_exit(UnspCore *c, const TrExit *x, uint16_t *b, int left, uint32_t ds, uint32_t flags);
uint32_t tr_host(UnspCore *c, uint32_t fn, uint16_t *sp, int left);        /* a game function that the host does itself (idle_hook) */
uint32_t tr_rd(uint32_t a);
void tr_wr(uint32_t a, uint32_t v);
uint32_t tr_rd_timed(UnspCore *c, uint32_t a, int left);                   /* for the registers that show the time */
void tr_divq(UnspCore *c);
uint32_t tr_get_fr(UnspCore *c);
void tr_set_fr(UnspCore *c, uint32_t v);
uint32_t tr_goto(UnspCore *c, uint32_t to, uint16_t *sp, int left, uint32_t sr);      /* go on at an address the game worked out */
uint32_t tr_reti(UnspCore *c, uint16_t *sp, int left);
#ifdef UNSP_TRVERIFY
uint32_t tr_rd_log(UnspCore *c, uint32_t a);
void tr_wr_log(UnspCore *c, uint32_t a, uint32_t v, uint32_t mask);        /* mask: the bits that matter to the game (the flags in a pushed sr mostly do not) */
extern uint32_t tr_live;                                                   /* what the game still looks at where the translated code ended: flags 1 2 4 8 (N Z S C), r1..r4 16 .. 128, ds 256, sb 512 */
#endif
#endif
