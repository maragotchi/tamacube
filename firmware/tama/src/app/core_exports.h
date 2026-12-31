// Functions and variables the emulator cores (src/core, src/meets) define but emu.h does not declare. The app uses them to
// tune the cores per game and to read their diagnostics.
#pragma once
#include "../core/emu.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- timing model (core/inc/cpu.h) ----------------------------------------------------------------------------------
// Instruction and memory timing: on, ROM-flash, ROM, I/O, LCD, other, IRQ, RAM, RAM-flash wait states. All zero = one
// cycle per instruction.
void tm_set(int on, int romf, int rom, int io, int lcd, int other, int irq, int ram, int ramf);
void tm_chip(Emu *e, int on);  // the chip's own bus timing, as the game's firmware has set it, for a game that runs without; back off
extern uint32_t hle_big_cyc;  // native redraws bigger than this many cycles are charged hle_big_pct instead
extern uint16_t hle_big_pct;
int hle_select_layout(const char *device);  // core/inc/hle.h: the native renderer of iD and 4U; 0 if this device has none

int cpu_call(Emu *e, uint32_t pc, uint32_t r6);  // runs one of the game's own routines; the game goes on as if nothing happened (core/inc/cpu.h)

// ---- memory (core/inc/mem.h) -----------------------------------------------------------------------------------------
extern uint8_t *rom_ff_page;         // the shared all-0xFF page erased ROM granules point at
extern const uint8_t *fetch_shadow;  // a copy of the IR driver's code in internal RAM (it is fetched ~1M times/s)
extern uint32_t fetch_shadow_lo, fetch_shadow_n;
extern uint64_t (*rtc_wall_us)(void);  // the game's calendar follows this wall clock

// the m!x's infrared port (core/inc/l27.h): the toy-to-toy link's bytes, carried by app/mix_link.cpp
void mix_ir_attach(void (*tx)(Emu *e, uint8_t byte));
int mix_ir_on(const Emu *e);
int mix_ir_room(void);
int mix_ir_receive(const uint8_t *p, int n);
void mix_ir_drop(void);
void mix_ir_quick(int on);
void mix_link_native(int on);
void mix_link_stats(uint32_t *pictures, uint32_t *pix, uint32_t *waits);
void mix_get_stats(uint32_t *calls, uint32_t *pix, uint32_t *words, uint32_t *us);  // m!x native drawing/saving (core/inc/mixdraw.h)
extern uint8_t mix_slice_ran;  // set by each slice of native m!x drawing
extern uint32_t (*mix_lag_cyc)(void);
void mix_pic_counts(uint32_t *calls, uint32_t *work);  // m!x picture helpers run natively, the colours and bytes they went through (core/inc/mixpic.h)
void mix_quick_counts(uint32_t *quick, uint32_t *plain);  // m!x redraws that answered a key on a still screen / all others
// ---- Plus Color renderer (core/inc/hle_pc.h) -------------------------------------------------------------------------
void hlepc_get_cfg(uint32_t *objcnt, uint32_t *objtab);  // address of the picture-object count and table
void hlepc_get_tabs(uint32_t *hi, uint32_t *lo);         // the colour tables (high and low byte of each RGB565 entry)
void hlepc_repaint(Emu *e, int y0, int y1, int x0,
                   int x1);  // draws rows y0..y1 of the room with the game's own routine
int hlepc_find(Emu *e);           // looks the picture list up now, not at the game's next drawing (hlepc_get_cfg has it then)
int hlepc_drawing(const Emu *e);  // the game is part-way through drawing: hlepc_repaint has to wait

// the 4U's NFC chip (core/pn512.c): the frames one toy sends another, carried by app/fouru_link.cpp
extern void (*pn512_air_tx)(const uint8_t *frame, int len);
extern int (*pn512_air_rx)(uint8_t *out, int max);

// ---- link (core/link_esp.c, core/linkff.h) ---------------------------------------------------------------------------
extern uint64_t (*link_clock)(void);
extern int link_hb_enable;
extern uint32_t link_slack_us, link_lead_us;  // how far ahead of the peer we may run / delivery delay
extern double ir_data_emu;
void link_close(Link *l);
int link_should_wait(Link *l);
void link_window_end(Link *l);
int link_data_pending(Link *l);
int link_ahead_dbg(Link *l, long long *ahead, long long *heard_ago, int *frozen);
int link_elastic_dbg(Link *l, char *out, int n);
int periph_link_wanted(Emu *e);  // the game uses its infrared port, or waits for a friend to call (core/inc/periph.h)
extern uint32_t lkprof_cyc[6], lkprof_n[6];

// ---- IR diagnostics (core/inc/periph.h) ------------------------------------------------------------------------------
struct IrbEv {  // one byte of the UART IR byte ring
  double t;
  uint8_t k, b, pad[2];
  uint32_t w;
};
extern struct IrbEv *irb;
extern unsigned irb_mask, irb_n;
extern double irg_code_at;
extern uint16_t *irlog;
extern uint32_t irlog_n_tx, irlog_n_rx, *irlog_t;
extern uint32_t irg_late_n, irg_late_max_us, irg_late_span, irg_late_pc, irg_late_hz;

#ifdef __cplusplus
}
#endif
