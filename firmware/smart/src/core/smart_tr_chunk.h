/* The start of every generated smart_tr_N.c: what the translated code is written with. (Several moderate files: the compiler handles them far better than one big one.) */
#pragma GCC optimize ("Os")
#include <stdint.h>
#ifdef ESP_PLATFORM
#include <esp_attr.h>
#define TR_STR2(x) #x
#define TR_STR(x) TR_STR2(x)
#define TR_HOT __attribute__((section(".iram_hot." TR_STR(__COUNTER__))))      /* the translated functions live in internal instruction RAM (own section: see hot.ld): the flash cache is far too small for them */
#define SM_RAMSPLIT
#else
#define TR_HOT
#endif
#define TR_COLD                                            /* the rarer code stays in flash */
#include "smart_trt.h"
#define TR_VAL(p) ((uint32_t)((p) - TR_BASE))
#ifdef UNSP_TRVERIFY
#define TR_LD(p) tr_rd_log(c, TR_VAL(p))
#define TR_ST(p, v) tr_wr_log(c, TR_VAL(p), (v), 0xffff)
#define TR_RD(a) tr_rd_log(c, (a))
#define TR_WR(a, v) tr_wr_log(c, (a), (v), 0xffff)
#define TR_RDT(a, l) tr_rd_log(c, (a))
#define TR_STSR(p, sr, live) tr_wr_log(c, TR_VAL(p), (sr), 0x3f | ((live) & 1 ? U_N : 0) | ((live) & 2 ? U_Z : 0) | ((live) & 4 ? U_S : 0) | ((live) & 8 ? U_C : 0) | ((live) & 256 ? 0xfc00 : 0))
#define TR_LIVE(m) (tr_live = (m))
#else
#define TR_LD(p) ((uint32_t)*(const uint16_t *)(p))
#define TR_ST(p, v) (*(p) = (uint16_t)(v))
#define TR_RD(a) tr_rd((a))
#define TR_WR(a, v) tr_wr((a), (v))
#define TR_RDT(a, l) tr_rd_timed(c, (a), (l))
#define TR_STSR(p, sr, live) TR_ST(p, sr)
#define TR_LIVE(m) ((void)0)
#endif
#ifdef ESP_PLATFORM
#define TR_COUNT(n) ((void)0)                              /* the instruction count is only a statistic: on the board the code is smaller and faster without it */
#else
#define TR_COUNT(n) (c->instr += (n))
#endif
/* A register or flag that nothing looks at any more may be handed on without ever having been set. clang takes that as a promise that it cannot happen, so the PC gives them a value */
#if defined(ESP_PLATFORM) || defined(TR_JUNK)               /* (TR_JUNK: a test build that fills them with junk, -ftrivial-auto-var-init=pattern) */
#define TR_0
#else
#define TR_0 = 0
#endif
#ifdef TR_STATS
void tr_deeper(int k, int way);
#define TR_CALL(k, e) ({ tr_deeper((k), 1); const uint32_t y_ = (e); tr_deeper((k), -1); y_; })
#else
#define TR_CALL(k, e) (e)
#endif
#define TR_SETBP(p) (c->r[U_BP] = TR_VAL(p))
#define TR_FLAGS(e) (v = (e))
/* the game's return: sr and the address come off the stack */
#define TR_RET(p) do { uint32_t sr_ = TR_LD(p), pc_ = TR_LD((p) + 1); c->r[U_SR] = sr_; c->r[U_SP] = TR_VAL((p) + 1); c->left = left; return ((sr_ & 0x3f) << 16) | pc_; } while (0)
#include "smart_tr_head.h"
