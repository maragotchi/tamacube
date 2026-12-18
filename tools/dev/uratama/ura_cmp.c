/* Lockstep build for cmp_brick.py: the core with its interrupt timing handed to BrickEmuPy.
 *   python -m ziglang cc -O2 -shared -o ura_cmp.dll ura_cmp.c */
#include "../../../firmware/tama/src/uratama/ura_core.c"
#include <stdlib.h>
#define EXPORT __declspec(dllexport)
static Ura U; static uint8_t *rom;
EXPORT void c_init(const uint8_t *r, uint32_t n) { rom = malloc(n); memcpy(rom, r, n); ura_init(&U, rom, n); U.s = 0xFF; }
EXPORT void c_regs(uint32_t *o) { o[0] = U.pc; o[1] = U.a; o[2] = U.x; o[3] = U.y; o[4] = U.s; o[5] = U.p; o[6] = U.halted; o[7] = U.int_en; }
EXPORT void c_step(void) {          /* one instruction, no interrupt check of its own */
    const unsigned c = step(&U); U.cycles += c; U.instr++; advance(&U, c);
}
EXPORT void c_irq(void) { interrupt(&U, 0xFFFE, 0); U.cycles += 7; }
EXPORT void c_wake(void) { U.halted = 0; U.reg[R_CPU] = 2; }
EXPORT void c_keys(int k) { ura_set_keys(&U, (uint8_t)k); }
EXPORT void c_mem(uint8_t *o) { memcpy(o, U.ram, 0x500); memcpy(o + 0x500, U.dram, 0x200); }
EXPORT int c_crashed(void) { return U.crashed; }
EXPORT void c_setirq(int ireq, int wake) { U.ireq = (uint8_t)ireq; U.wake_req = (uint8_t)wake; }
EXPORT uint64_t c_cycles(void) { return U.cycles; }
EXPORT void c_irq_free(void) { interrupt(&U, 0xFFFE, 0); }   /* entry with no cycles of its own (as BrickEmuPy) */
