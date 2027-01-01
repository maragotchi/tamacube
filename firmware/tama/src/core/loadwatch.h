/* The toy's own start menu after a press of its reset button, watched from the picture.
 *
 * A colour game that is left (power off, another game) comes back with a press of its reset button: its own WAIT, then its start
 * menu (LOAD / RESET, CONTINUE / RESET ALL, RESUME / RESET ...). The toy's LOAD brings its own last save, which can be hours old;
 * the app has the game exactly as it was left (snapshot.h). This says when the app puts that game back:
 *   - the first entry of the start menu is picked (B with the menu as it came up: the hand on its first entry), or
 *   - no start menu comes (a toy with no save of its own begins a new game without asking);
 * and when the toy goes its own way: another entry is picked and the menus are left, or the toy writes its flash.
 * `own` ("Reset device" in the menu, the toy's reset button pressed by the owner): the first entry is the toy's own LOAD as well, its own
 * last save. The menu is still watched, so the game as it was left stays the saved one until the toy has left its menus.
 *
 * Told from the picture alone, no ROM addresses: every one of these toys (Plus Color to m!x) draws the same pointing hand, 16 x 14,
 * beside the entry it is on (at 6,34 and 6,50; the m!x at 7,20 and 7,43), and its start menu comes up with the hand on the first entry.
 * The keys are kept from the toy until that menu stands still, so the picture kept is the menu with the hand on its first entry; a B
 * is kept back until the picture stands still as well, so what is compared is what the toy would act on.
 * Left alone for about 30 s the toy switches its screen off with the menu still up, and the next key wakes it. That is not the menus
 * gone. A key still down once the screen is back on is a press to the Plus Color (a B held 0.8 s woke it and picked its own LOAD; the
 * others only woke), so the toy gets a key pressed in the dark as a short tap, over before its screen is on (0.18 s at the earliest),
 * and the key counts again once it is let go.
 * The PC runs are in logs/issue16_1231 (lw.c). */
#ifndef LOADWATCH_H
#define LOADWATCH_H

#include "emu.h"

enum { LW_OFF = 0, LW_WAITING, LW_SETTLING, LW_MENU, LW_CHOICE, LW_PRESS };
enum { LW_NOTHING = 0, LW_PUT_BACK, LW_OWN };   /* the verdict: put the game back as it was left / the toy goes its own way */
enum { LW_WHY_FIRST_ENTRY = 1, LW_WHY_NO_MENU, LW_WHY_FLASH, LW_WHY_MENUS_GONE, LW_WHY_NEVER_STILL };
#define LW_KEY_B 2

/* in emulated seconds */
#define LW_LOOK_S 0.05              /* between two looks at the picture */
#define LW_SETTLE_LOOKS 4           /* the menu stands once it is the same for this many looks */
#define LW_SETTLE_MOST_S 3.0        /* a hand on a picture that never stands still: not a start menu */
#define LW_NO_MENU_S 15.0           /* the latest start menu comes 8.5 s after the reset (the 4U); none by now: the toy has no save */
#define LW_MENUS_GONE_S 3.0         /* no hand for this long: the toy has left its start menus */
#define LW_CHOICE_LOOK_S 0.03
#define LW_CHOICE_LOOKS 3
#define LW_CHOICE_MOST_S 0.5
#define LW_PRESS_S 0.15             /* the B that was kept back, as the toy gets it */
#define LW_WAKE_S 0.06              /* a key pressed while the toy's screen is off, as the toy gets it */

typedef struct LoadWatch {
    uint8_t  state, verdict, why;
    uint8_t  same;                  /* looks in a row with the same picture */
    uint8_t  before;                /* the keys at the last step */
    uint8_t  held;                  /* keys down since before the menu stood: the toy's only after they are let go */
    uint8_t  dark, wake;            /* the toy's screen is off; the key that wakes it, given to the toy until `until` */
    uint8_t  own;                   /* the owner pressed the reset button: the first entry is the toy's own as well */
    uint64_t menu, last;            /* the start menu with the hand on its first entry; the picture at the last look */
    double   began, look, hand, until;
    uint64_t flash;                 /* the toy's flash writes when the watch began */
} LoadWatch;

static const uint16_t lw_hand_rows[14] = {0x0ffc, 0x3202, 0x41ff, 0x81ff, 0x8cfe, 0x87d0, 0x8798,
                                          0xc658, 0xcfd8, 0xe3b8, 0x90f0, 0x5fe0, 0x3f80, 0x1c00};

/* The pointing hand is somewhere on the picture: its 16 x 14 shape, drawn on white. */
static int lw_hand(const Emu *e)
{
    if (!e->lcd.sleep_out || !e->lcd.disp_on) return 0;
    for (int y = 0; y + 14 <= PANEL_H; y++) {
        const uint16_t *row = e->lcd.gram[y];
        for (int x = 0; x + 16 <= PANEL_W; x++) {
            if (row[x] != 0xFFFFu || row[x + 4] == 0xFFFFu) continue;   /* its top row: four white, then ink */
            int r = 0;
            for (; r < 14; r++) {
                const uint16_t *p = e->lcd.gram[y + r] + x;
                uint16_t bits = 0;
                for (int c = 0; c < 16; c++) bits = (uint16_t)(bits << 1 | (p[c] != 0xFFFFu));
                if (bits != lw_hand_rows[r]) break;
            }
            if (r == 14) return 1;
        }
    }
    return 0;
}

static uint64_t lw_picture(const Emu *e)
{
    uint64_t h = 1469598103934665603ull;
    for (int y = 0; y < PANEL_H; y++) {
        const uint16_t *row = e->lcd.gram[y];
        for (int x = 0; x < PANEL_W; x++) h = (h ^ row[x]) * 1099511628211ull;
    }
    return h;
}

/* After the reset-button press on a game that was put back as it was left. */
static void loadwatch_begin(LoadWatch *w, const Emu *e)
{
    memset(w, 0, sizeof *w);
    w->state = LW_WAITING;
    w->began = w->look = e->emu_secs;
    w->flash = e->flash_programs + e->flash_erases;
}

static void lw_end(LoadWatch *w, int verdict, int why)
{
    w->state = LW_OFF;
    w->verdict = (uint8_t)verdict;
    w->why = (uint8_t)why;
}

/* The app has acted on the verdict. */
static void loadwatch_done(LoadWatch *w) { w->state = LW_OFF; w->verdict = LW_NOTHING; }

/* Once a tick while state or verdict is set. `keys`: the keys as they are now; returns what the toy gets of them. */
static uint8_t loadwatch_step(LoadWatch *w, const Emu *e, uint8_t keys)
{
    if (w->verdict == LW_PUT_BACK) return 0;    /* until the app has put the game back nothing reaches the toy */
    if (w->state == LW_OFF) return keys;
    const double now = e->emu_secs;
    if (e->flash_programs + e->flash_erases != w->flash) {
        lw_end(w, LW_OWN, LW_WHY_FLASH);
        return keys;
    }
    const uint8_t pressed = keys & (uint8_t)~w->before;
    w->before = keys;
    switch (w->state) {
    case LW_WAITING:
    case LW_SETTLING: {
        if (now < w->look) return 0;
        w->look = now + LW_LOOK_S;
        if (!lw_hand(e)) {
            w->state = LW_WAITING;
            if (now - w->began > LW_NO_MENU_S) lw_end(w, LW_PUT_BACK, LW_WHY_NO_MENU);
            return 0;
        }
        const uint64_t h = lw_picture(e);
        if (w->state == LW_WAITING) {
            w->state = LW_SETTLING;
            w->last = h;
            w->same = 0;
            w->until = now + LW_SETTLE_MOST_S;
            return 0;
        }
        if (h != w->last) {
            w->last = h;
            w->same = 0;
            if (now > w->until) { lw_end(w, LW_OWN, LW_WHY_NEVER_STILL); return keys; }
            return 0;
        }
        if (++w->same < LW_SETTLE_LOOKS) return 0;
        w->menu = h;
        w->state = LW_MENU;
        w->hand = now;
        w->held = keys;
        return 0;
    }
    case LW_MENU:
        if (!e->lcd.sleep_out || !e->lcd.disp_on) {    /* the toy's screen is off: a key wakes it, and that is all it may do */
            w->dark = 1;
            w->hand = now;
            w->held |= keys;
            if (w->wake) {
                if (now < w->until) return w->wake;
                if (!keys) w->wake = 0;         /* let go and still dark: the next press is another tap */
                return 0;
            }
            if (!keys) return 0;
            w->wake = keys;
            w->until = now + LW_WAKE_S;
            return keys;
        }
        if (w->dark) {                          /* on again */
            w->dark = 0;
            w->wake = 0;
            w->held |= keys;
            w->hand = now;
        }
        w->held &= keys;
        keys &= (uint8_t)~w->held;
        if (pressed & keys & LW_KEY_B) {        /* kept back until the picture stands still */
            w->state = LW_CHOICE;
            w->last = lw_picture(e);
            w->same = 0;
            w->look = now + LW_CHOICE_LOOK_S;
            w->until = now + LW_CHOICE_MOST_S;
            return 0;
        }
        if (now >= w->look) {
            w->look = now + LW_LOOK_S;
            if (lw_hand(e)) w->hand = now;
            else if (now - w->hand > LW_MENUS_GONE_S) lw_end(w, LW_OWN, LW_WHY_MENUS_GONE);
        }
        return keys;
    case LW_CHOICE: {
        if (now < w->look) return 0;
        w->look = now + LW_CHOICE_LOOK_S;
        const uint64_t h = lw_picture(e);
        if (now <= w->until) {
            if (h != w->last) { w->last = h; w->same = 0; return 0; }
            if (++w->same < LW_CHOICE_LOOKS) return 0;
        }
        if (h == w->menu && !w->own) {          /* the menu as it came up: its first entry */
            lw_end(w, LW_PUT_BACK, LW_WHY_FIRST_ENTRY);
            return 0;
        }
        w->state = LW_PRESS;                    /* something else: the toy's own business, it gets its B now */
        w->until = now + LW_PRESS_S;
        return LW_KEY_B;
    }
    case LW_PRESS:
        if (now < w->until) return LW_KEY_B;
        w->state = LW_MENU;
        w->hand = now;
        w->look = now;
        w->held = keys;                         /* a B still down is the press the toy has just had */
        return 0;
    }
    return keys;
}

#endif
