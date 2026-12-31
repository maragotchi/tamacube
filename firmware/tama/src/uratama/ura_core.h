/* Tamagotchi Uratama (Ura Jinsei Enjoy! Tamagotchi Plus, 2006) emulation core: a Sunplus SPLB32-class 6502 chip.
 * Platform independent: used by the PC test harness (tools/dev/uratama) and by the ESP32 firmware.
 * Hardware facts from BrickEmuPy's SPLB32 core and its TamagotchiUratama_v16.0.brick (github.com/azya52/BrickEmuPy, CC0 1.0), checked
 * against the ROM's own code:
 *   0000-003F registers                     0040-04FF RAM (stack at 0100-01FF)          3E00-3FFF LCD RAM (512 bytes)
 *   4000-BFFF 32 KB bank: file (reg 00 & 15) * 8000 + (addr & 7FFF)                       C000-FFFF file 4000-7FFF (fixed)
 *   4 MHz main clock, CPU = 4 MHz / 4 = 1 MHz; 32768 Hz crystal for the time base and timer 1.
 *   Keys on port A bits 0-2 (A, B, C; 1 = pressed). EEPROM 24C16 (2 KB) on port C: SDA bit 3, SCL bit 2. IR on port B.
 *   LCD 32 x 30 dots plus ten icons (LCD RAM byte 114 bits 3-7 = top row left to right, byte 119 bits 7-3 = bottom row).
 *   NMI = the low-voltage detector: it never fires on a good battery. */
#ifndef URA_CORE_H
#define URA_CORE_H
#include <stdint.h>
#include "../tamago/con_ir.h"

#define URA_ROM_SIZE   0x80000u
#define URA_EEPROM     2048
#define URA_W          32
#define URA_H          30
#define URA_ICONS      10
#define URA_CLOCK_HZ   1000000u      /* CPU cycles per second */

#define URA_KEY_A      1
#define URA_KEY_B      2
#define URA_KEY_C      4

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ura {
    /* CPU */
    uint8_t  a, x, y, s, p;
    uint16_t pc;
    uint64_t cycles, instr;
    int      crashed; uint8_t crash_op; uint16_t crash_pc;
    /* memory */
    const uint8_t *rom; uint32_t rom_len;
    uint8_t  reg[0x40], ram[0x500], dram[0x200];
    /* interrupts and timing */
    uint8_t  ireq, int_en, wake_ctrl, wake_req;
    int      halted;
    uint64_t next_tick;                 /* CPU cycle of the next 1024 Hz time-base step */
    uint32_t t1k;                       /* 1024 Hz counter */
    uint32_t tm0, tm1; uint32_t tm0_reload, tm1_reload;
    uint32_t tm1_acc;                   /* timer 1: what is left of its current 32 kHz count, in 1/32768 CPU cycles (int32) */
    uint64_t tm0_sync;                  /* ura_run's target cycle (what a pass overshot is owed by the next) */
    /* sound: the tone generator toggles on timer 0 overflows when channel 0 is in tone mode */
    uint32_t tone_toggles;
    /* devices */
    uint8_t  keys;
    uint8_t  eeprom[URA_EEPROM]; int eeprom_dirty;
    struct { int scl, sda, state, n, bits, out, reading, ack, page; uint8_t byte_out; uint16_t addr; } ee;
} Ura;

/* The infrared port (con_ir.h): receiver on port B bit 2, LED on port B bit 0. NULL: nobody there, as before there was a link. */
extern ConIr *ura_ir;

void     ura_init(Ura *u, const uint8_t *rom, uint32_t len);   /* power on (the EEPROM keeps what it holds) */
void     ura_reset(Ura *u);
void     ura_run(Ura *u, uint32_t cycles);                       /* run about this many CPU cycles */
void     ura_set_keys(Ura *u, uint8_t keys);
uint8_t  ura_peek(Ura *u, uint16_t a);
/* the picture: 32 x 30 bytes, 0 or 1 */
void     ura_picture(const Ura *u, uint8_t *out);
/* the ten icons: 0 off, 1 on (top row left to right, then the bottom row; the last is the attention icon) */
void     ura_icons(const Ura *u, uint8_t *out);
/* the tone now sounding in Hz (0 = silent) */
uint32_t ura_tone_hz(const Ura *u);
/* one row of icon `icon`'s 48 x 48 art: 12 bytes, two bits a pixel (iconArtPixel in app/tamago.h) */
const uint8_t *ura_icon_row(int icon, int row);
/* the whole machine (CPU, RAM, LCD, timers, EEPROM) for a saved game; load refuses a blob of the wrong size or tag */
uint32_t ura_state_size(void);
void     ura_state_save(const Ura *u, uint8_t *out);
int      ura_state_load(Ura *u, const uint8_t *in, uint32_t size);

#ifdef __cplusplus
}
#endif
#endif
