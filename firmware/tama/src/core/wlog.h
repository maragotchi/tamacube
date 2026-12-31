/* What the game has written into its RAM since a given moment.
 *
 * The idle detector (idle.h) has to know whether the RAM is the same at two visits of an address. It compared two hashes of all of it, 48 KB
 * (the m!x 80): 1.5 ms of the board's time each, and it emptied the data cache. On the P's "TAMA iDL, CONNECT..." that was 37 % of the CPU
 * (24 December). Now the 16-byte blocks that are written in between are noted with what they held before, and at the second visit only
 * those are compared: the same answer for the cost of the few writes there are.
 *
 * Every write to the game's RAM passes one of the places that call wlog_write: the accessors in inc/cpu.h and inc/mem.h, inc/mixdraw.h, and
 * the app where it writes there itself. The decoded code of inc/blocks.h hangs on the same call: a write into it throws it away. */
#ifndef WLOG_H
#define WLOG_H

#include "emu.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WLOG_BLOCK  16u
#define WLOG_MAIN   (A0RAM_MAX + IVRAM_MAX + DSTRAM_MAX)          /* one after the other in Emu */
#define WLOG_BLOCKS ((WLOG_MAIN + 0x8000u) / WLOG_BLOCK)          /* ... and the m!x chip's own 32 KB */
#define WLOG_MAX    96                                            /* more than this and the loop is busy, not idle */

typedef struct {
    uint8_t  on, over;                                            /* noting; more blocks than there is room for */
    uint16_t n;
    uint16_t block[WLOG_MAX];
    uint32_t was[WLOG_MAX][WLOG_BLOCK / 4];
    uint32_t noted[WLOG_BLOCKS / 32];
} WriteLog;
extern WriteLog wlog;

void wlog_note(Emu *e, const uint8_t *p, uint32_t size);          /* before `size` bytes at p change */
extern uint32_t blk_ram_hi;                                       /* below this address in the RAM there is code that is kept decoded (inc/blocks.h) */
void blk_ram_written(uint32_t at, uint32_t size);
static inline void wlog_write(Emu *e, const uint8_t *p, uint32_t size)
{
    if (wlog.on) wlog_note(e, p, size);
    if ((uint32_t)(p - e->a0ram) < blk_ram_hi) blk_ram_written((uint32_t)(p - e->a0ram), size);
}
void wlog_start(void);
int  wlog_same(Emu *e);                                           /* is all that was written since wlog_start as it was? */

#ifdef __cplusplus
}
#endif

#endif
