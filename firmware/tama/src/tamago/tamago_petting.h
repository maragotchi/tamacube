/* Stroking the Tamagotchi in the Tama-Go and the Friends: a tap in its room and it comes up to the glass, stroked it gets happier (the same scene,
 * beats and tunes as the Plus Color's in app/petting.cpp and the Meets' in meets/meets_petting.c). Plain C over the core: the board
 * (app/tamago.cpp) and the PC test run the same code. The game goes on underneath, without the Tamagotchi (draw_skip in tamago_core.h): its own
 * picture is the room. Every picture in the scene is the game's own: both ROMs have the same set for each character, a baby too, with a walk, a
 * calm and a happy face close up, and the view from behind. */
#ifndef TAMAGO_PETTING_H
#define TAMAGO_PETTING_H
#include "tamago_core.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { TPET_TUNE_NONE, TPET_TUNE_MARK, TPET_TUNE_STEP, TPET_TUNE_STROKE, TPET_TUNE_HAPPIER, TPET_TUNE_WIN, TPET_TUNE_CANNOT, TPET_TUNE_HAPPY };   /* as pettingTune in app/petting.cpp has them */
enum { TPET_DREW = 1, TPET_OVER = 2, TPET_HAPPIER = 4 };      /* what tg_pet_step returns, or'ed */
enum { TPET_NOT_HERE, TPET_CANNOT, TPET_CAN };
typedef struct {
    uint8_t frame[TG_LCD_W * TG_LCD_H];      /* the picture to show, a shade 0-3 each, as tg_render gives it */
    uint8_t tune;                            /* the tune to start now (the caller plays it and sets it back to 0) */
    int given;                               /* how many times it was happy in this scene */
    int points;                              /* hearts that went into the game's own HAPPY: one, for the whole scene */
    /* inside */
    uint8_t room[TG_LCD_W * TG_LCD_H];
    uint8_t sign, last_sign; uint32_t dice;  /* what stands beside it now: hearts, sparkles or notes */
    uint8_t arrival;                         /* how it came last, counted from 1 (0: not yet): the next one is another */
    uint8_t phase, beat, greeted, side, stroked, touched, clear; int8_t reaction;
    uint32_t last_beat, last_touch, last_move, last_trill, calm_since, last_ms, stroked_ms, next_happy, drawn; uint64_t skip_from;
    int from_x, from_y;
    uint16_t set, end; uint8_t through; int home_x, home_y;   /* the character's first picture and the one after its last, the shade that is see-through in them */
    uint8_t finish;                          /* its last big finish, counted as arrival is */
    struct { int8_t x, y; uint8_t beats; } heart[4];
} TamagoPet;
int tg_pet_can(const TamaGo *t, TamagoPet *p);                                  /* TPET_NOT_HERE: not its room; TPET_CANNOT: asleep, ill, starving */
int tg_pet_start(TamaGo *t, TamagoPet *p, uint32_t ms, uint32_t random);        /* 1: the scene is on */
int tg_pet_step(TamaGo *t, TamagoPet *p, uint32_t ms, int down, int x, int y, int cancel);   /* x, y on a 128 x 128 field; cancel 1: over at once, 2: it goes home */
void tg_pet_stop(TamaGo *t);                                                    /* the scene is dropped (the game is left, saved ...): the game draws it again */
#ifdef __cplusplus
}
#endif
#endif
