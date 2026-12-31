/* Tamagotchi Connection v3 (US/EU ROM, 512 KB) emulation core: a 6502 in a GeneralPlus SPLB32.
 * Platform independent: used by the PC tool (tools/dev/v3) and by the ESP32 firmware (src/app/tamago.cpp, model "v3").
 * The hardware model (registers, timers, ports, LCD layout, EEPROM) follows BrickEmuPy's cores/SPLB32.py, its
 * peripherals/HT24LC08.py and assets/Tamagotchi_v3.svg + Tamagotchi_v3_eu.brick (github.com/azya52/BrickEmuPy, CC0).
 * Memory map:
 *   0000-003F registers           0040-04FF RAM            3E00-3FFF LCD RAM (the dots are in 3E00-3EFF)
 *   4000-BFFF ROM bank (register 00, 32 KB banks)            C000-FFFF fixed: ROM file 4000-7FFF (vectors at file 7FFA)
 * The LCD is 32 x 30 dots plus ten icons. Keys are port A bits 0-2 (left, middle, right). The save lives in a 24C08 on port D. */
#ifndef V3_CORE_H
#define V3_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "con_ir.h"

#define V3_ROM_SIZE   0x80000u
#define V3_CLOCK_HZ   4000000u      /* master clock; the CPU runs one cycle every 4 of these (divider 2) unless the game changes it */
#define V3_LCD_W      32
#define V3_LCD_H      30
#define V3_ICONS      10

#define V3_KEY_A      1             /* left */
#define V3_KEY_B      2             /* middle */
#define V3_KEY_C      4             /* right */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V3 V3;
struct V3 {
    /* CPU */
    uint8_t  a, x, y, s, p;
    uint16_t pc;
    uint64_t cycles;                 /* master clock cycles since reset */
    uint64_t instr;
    int      crashed; uint8_t crash_op; uint16_t crash_pc;
    /* memory */
    uint8_t  ram[0x500];
    uint8_t  lcd[0x200];
    uint8_t  bank;
    /* SPLB32 registers */
    uint8_t  pdir[4], pattr[4], platch[4], pin0[4], pin1[4];
    uint8_t  int_ctrl, ireq, nmi_ctrl, nmireq, wake_ctrl, wakereq, timebase, timer_ctrl;
    uint8_t  cpu_div, cpu_on, clk32k, lcd_ctrl1, mirror, nibble;
    uint8_t  aud_ctrl[2], aud_data[2];
    uint32_t tm0, tm0_reload, tm1, tm1_reload, t1khz;
    int64_t  tm0_cnt, tm1_cnt, t1khz_cnt;   /* in 1/16 master cycles (the 32768 Hz divider is not a whole number) */
    /* devices */
    uint8_t  keys;
    uint8_t  eeprom[1024];
    int      eeprom_dirty;
    struct { int state, bits, ack; uint32_t addr; uint8_t scl, sda, rx, tx; } ee;
    /* ---- not saved ---- */
    const uint8_t *rom;
    const uint8_t *fixed;            /* C000-FFFF: rom + 0x4000, or a copy in fast memory (v3_set_fixed_copy) */
    uint32_t pend;                   /* cycles run but not yet given to the timers (inside v3_run) */
    int32_t  budget;                 /* cycles until a timer or the time base can next do something */
    void   (*on_tone)(V3 *t, int channel, uint32_t hz, uint8_t volume);  /* a channel's tone changed (hz 0 = silent) */
    void   *user;
};

/* The infrared port (con_ir.h): receiver on port B bit 2, LED on port C bit 2. NULL: nobody there, as before there was a link. */
extern ConIr *v3_ir;
void v3_init(V3 *t, const uint8_t *rom);   /* rom: V3_ROM_SIZE bytes; resets (EEPROM cleared) */
void v3_reset(V3 *t);                       /* power-on reset, keeps the EEPROM */
void v3_run(V3 *t, uint32_t cycles);        /* run about this many master cycles */
void v3_set_keys(V3 *t, uint8_t keys);
void v3_set_fixed_copy(V3 *t, const uint8_t *copy16k);   /* copy16k: the ROM file's 4000-7FFF, in faster memory */
int  v3_looks_like_rom(const uint8_t *head, const uint8_t *vectors6, uint32_t size);   /* head: file 0..15, vectors6: file 7FFA..7FFF */
void v3_render(const V3 *t, uint8_t *px);   /* 32 x 30 bytes, 0 or 3 */
void v3_icons(const V3 *t, uint8_t *ic);    /* 10 bytes, 0 or 3: top row left to right, then the bottom row */
int  v3_sleeping(const V3 *t);

uint32_t v3_state_size(void);
void v3_state_save(const V3 *t, uint8_t *out);
int  v3_state_load(V3 *t, const uint8_t *in, uint32_t n);

#ifdef __cplusplus
}
#endif
#endif
