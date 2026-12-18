/* ROM read trace for working out the text (translation): data reads only, opcode fetches left out.
 *   python -m ziglang cc -O2 -shared -DURA_TRACE -o ura_trace.dll ura_trace.c */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define EXPORT __declspec(dllexport)
struct Ura;
int ura_trace_fetching = 0;
static uint32_t *log_buf, *log_pc; static uint32_t log_n, log_max; static int log_on;
static uint16_t cur_pc;
void ura_trace_read(struct Ura *u, uint32_t o, uint16_t a) { (void)u; (void)a; if (log_on && !ura_trace_fetching && log_n < log_max) { log_pc[log_n] = cur_pc; log_buf[log_n++] = o; } }
#include "../../../firmware/tama/src/uratama/ura_core.c"
static Ura U; static uint8_t *rom;
EXPORT void t_init(const uint8_t *r, uint32_t n, uint32_t max) { rom = malloc(n); memcpy(rom, r, n); ura_init(&U, rom, n); log_buf = malloc(max * 4); log_pc = malloc(max * 4); log_max = max; }
EXPORT const uint32_t *t_pcs(void) { return log_pc; }
EXPORT void t_step_run(uint32_t c) { uint64_t end = U.cycles + c; while (U.cycles < end && !U.crashed) { cur_pc = U.pc; ura_run(&U, 1); } }
EXPORT void t_run(uint32_t c) { ura_run(&U, c); }
EXPORT void t_keys(int k) { ura_set_keys(&U, (uint8_t)k); }
EXPORT void t_log(int on) { log_on = on; if (on) log_n = 0; }
EXPORT uint32_t t_count(void) { return log_n; }
EXPORT const uint32_t *t_buf(void) { return log_buf; }
EXPORT void t_picture(uint8_t *o) { ura_picture(&U, o); }
EXPORT uint8_t t_peek(uint16_t a) { return ura_peek(&U, a); }
EXPORT uint16_t t_pc(void) { return U.pc; }
