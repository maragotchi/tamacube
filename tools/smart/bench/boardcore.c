/* The board's own Smart core (firmware/smart/src/core) as a library for the PC: the fast interpreter, the translated code, the split RAM and the page table,
 * as on the board. What an app calls is smart_if.h; the bench_ functions at the end are the bench's own. Built and driven by lab.py. */
#define UNSP_IRAM
#define UNSP_HOT
#define UNSP_INL inline __attribute__((always_inline))
#define UNSP_FAST
#define UNSP_FAST_ATTR
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define UNSP_FAST_ALLOC(n) sm_alloc(n)
#ifndef NO_TR
#define UNSP_TR
#endif
#ifndef SM_RAMSPLIT
#define SM_RAMSPLIT
#endif
#define SM_FAST
#define SM_NO_MAIN
#define SM_NO_FILE
#define EXPORT __declspec(dllexport)
#define AUDIO_RING (1 << 16)
void *sm_alloc(size_t n) { return calloc(1, n); }
#define SM_ALLOC(n) sm_alloc(n)
static double nowsec_base; static int nowsec_wall; static double nowsec_val;     /* the clock chip follows the wall clock on the board: the bench may set it */
#define SM_NOWSEC(c) (nowsec_wall ? nowsec_val : (double)(c)->cycles / cpu_hz)
#include "smart_flash.h"
uint16_t **fl_tbl; uint8_t *fl_dirty; volatile uint8_t fl_any_dirty;
static uint8_t *image; static uint32_t image_bytes; static uint32_t page_loads; static uint8_t *page_seen; static uint32_t *load_log; static uint32_t load_n; static int log_pages;
extern uint64_t bench_cycles(void);
uint16_t *fl_load(uint32_t page)       /* a page the game touches for the first time: on the board a 4 KB read from the card */
{
    page &= 4095; page_loads++;
    if (load_n < 1u << 20) { load_log[2 * load_n] = page; load_log[2 * load_n + 1] = (uint32_t)(bench_cycles() / 240000); load_n++; }
    fl_tbl[page] = (uint16_t *)(image + (size_t)page * 4096);
    return fl_tbl[page];
}
#include "smart_lib.h"
uint64_t bench_cycles(void) { return LC.cycles; }
#define UNSP_RD(c, a) (((a) < RAM_FAST_N) ? RAM_FAST_RD(a) : (((a) >= 0x9000u) ? fl_rd((a) - 0x9000u) : rd((c), (a))))
#define UNSP_WR(c, a, v) do { if ((a) < RAM_FAST_N) RAM_FAST_WR(a, v); else wr((c), (a), (v)); } while (0)
#include "unsp_core_impl.h"
uint16_t tr_mem_rd(UnspCore *c, uint32_t a) { a &= 0x3fffffu; return a < RAM_FAST_N ? RAM_FAST_RD(a) : c->rd(c, a); }
void tr_mem_wr(UnspCore *c, uint32_t a, uint16_t v) { a &= 0x3fffffu; if (a < RAM_FAST_N) RAM_FAST_WR(a, v); else c->wr(c, a, v); }
/* the bench's own exports */
EXPORT int bench_load(const char *rom)
{
    FILE *f = fopen(rom, "rb"); if (!f) return 1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (!image) image = (uint8_t *)malloc(16777216);
    memset(image, 0xff, 16777216); if (sz > 16777216) sz = 16777216; if (fread(image, 1, sz, f) != (size_t)sz) return 2; fclose(f); image_bytes = (uint32_t)sz;
    if (!fl_tbl) { fl_tbl = (uint16_t **)calloc(4096, sizeof(uint16_t *)); fl_dirty = (uint8_t *)calloc(4096, 1); load_log = (uint32_t *)malloc((size_t)8 << 20); }
    memset(fl_tbl, 0, 4096 * sizeof(uint16_t *)); memset(fl_dirty, 0, 4096);
    sm_set_flash_words(0x800000);
    return 0;
}
EXPORT void bench_drop_pages(void) { memset(fl_tbl, 0, 4096 * sizeof(uint16_t *)); }
EXPORT uint32_t bench_page_loads(void) { return page_loads; }
EXPORT uint32_t bench_load_log(uint32_t *out, uint32_t max) { uint32_t n = load_n < max ? load_n : max; memcpy(out, load_log, (size_t)n * 8); load_n = 0; return n; }
EXPORT int bench_save(const char *path) { FILE *o = fopen(path, "wb"); if (!o) return 1; fwrite(image, 1, 16777216, o); fclose(o); return 0; }
EXPORT void bench_nowsec(int on, double v) { nowsec_wall = on; nowsec_val = v; }
EXPORT uint64_t bench_fast_instr(void) { extern uint64_t unsp_fast_instr; return unsp_fast_instr; }
EXPORT const uint16_t *bench_io(void) { return io; }
EXPORT const uint16_t *bench_pal(void) { return palram; }
EXPORT const uint16_t *bench_spr(void) { return spram; }
