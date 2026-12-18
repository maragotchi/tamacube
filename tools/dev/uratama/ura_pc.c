/* PC harness for the Uratama core: a DLL for ura.py.
 *   python -m ziglang cc -O2 -shared -o ura_pc.dll ura_pc.c ../../../firmware/tama/src/uratama/ura_core.c */
#include "../../../firmware/tama/src/uratama/ura_core.h"
#include <stdlib.h>
#include <string.h>
#define EXPORT __declspec(dllexport)
static Ura U; static uint8_t *rom;
EXPORT int  u_init(const uint8_t *r, uint32_t n) { free(rom); rom = malloc(n); memcpy(rom, r, n); ura_init(&U, rom, n); return sizeof(Ura); }
EXPORT void u_run(uint32_t cycles) { ura_run(&U, cycles); }
EXPORT void u_keys(int k) { ura_set_keys(&U, (uint8_t)k); }
EXPORT void u_picture(uint8_t *out) { ura_picture(&U, out); }
EXPORT void u_icons(uint8_t *out) { ura_icons(&U, out); }
EXPORT uint32_t u_tone(void) { return ura_tone_hz(&U); }
EXPORT uint64_t u_cycles(void) { return U.cycles; }
EXPORT uint64_t u_instr(void) { return U.instr; }
EXPORT int  u_crashed(void) { return U.crashed ? (U.crash_op << 16 | U.crash_pc) : -1; }
EXPORT uint8_t u_peek(uint16_t a) { return ura_peek(&U, a); }
EXPORT void u_eeprom(uint8_t *out, int set) { if (set) memcpy(U.eeprom, out, URA_EEPROM); else memcpy(out, U.eeprom, URA_EEPROM); }
EXPORT int  u_halted(void) { return U.halted; }
/* for the lockstep check against BrickEmuPy (cmp_brick.py): one instruction (an interrupt entry counts as part of the next one) */
EXPORT void u_regs(uint32_t *o) { o[0] = U.pc; o[1] = U.a; o[2] = U.x; o[3] = U.y; o[4] = U.s; o[5] = U.p; o[6] = U.halted; o[7] = (uint32_t)U.cycles; }
EXPORT void u_step(void) { uint64_t i = U.instr; while (U.instr == i && !U.crashed) ura_run(&U, 1); }
EXPORT void u_ram(uint8_t *o) { for (int a = 0; a < 0x500; a++) o[a] = a < 0x40 ? 0 : U.ram[a]; memcpy(o + 0x500, U.dram, 0x200); }
EXPORT void u_dbg(uint32_t *o) { o[0] = U.ireq; o[1] = U.int_en; o[2] = U.t1k; o[3] = U.p; o[4] = (uint32_t)(U.next_tick / 1024u); o[5] = U.tm0; o[6] = U.tm1; o[7] = U.wake_req; }
EXPORT void u_poke(uint16_t a, uint8_t v) { if (a >= 0x40 && a < 0x500) U.ram[a] = v; }
EXPORT int u_save(uint8_t *o) { ura_state_save(&U, o); return ura_state_size(); }
EXPORT int u_load(const uint8_t *i, uint32_t n) { return ura_state_load(&U, i, n); }
EXPORT uint32_t u_state_size(void) { return ura_state_size(); }
