/* Stroking the Tamagotchi in the Meets games: a tap in its room and it comes up to the glass, stroked it gets happier (the same scene, beats
 * and tunes as the Plus Color's in app/petting.cpp). Plain C over MeetsCore: the boards (app/meets.cpp) and the PC test run the same code.
 * The game goes on underneath; the scene is a picture of its own, shown instead of the game's. Every picture in it is read from the game:
 * the Tamagotchi's own set (built by the firmware for an adult, in the ROM for a teen) and the game's heart and "!". */
#ifndef MEETS_PETTING_H
#define MEETS_PETTING_H
#include "meets_core.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { MPET_BIG_POSES = 9, MPET_COLOURS = 24, MPET_ABOVE = 6 };
enum { MPET_TUNE_NONE, MPET_TUNE_MARK, MPET_TUNE_STEP, MPET_TUNE_STROKE, MPET_TUNE_HAPPIER, MPET_TUNE_WIN, MPET_TUNE_CANNOT, MPET_TUNE_HAPPY };   /* as pettingTune in app/petting.cpp has them */
enum { MPET_DREW = 1, MPET_OVER = 2, MPET_HAPPIER = 4 };      /* what meets_pet_step returns, or'ed */
enum { MPET_NOT_HERE, MPET_CANNOT, MPET_CAN };
typedef struct { uint32_t base; uint8_t layered; uint32_t big[MPET_BIG_POSES], small_[4]; } MeetsPetSet;
typedef struct {
    uint16_t *frame, *room;            /* 128 x 128 RGB565 each, given by the caller: the picture to show, and the room without it */
    uint8_t tune;                      /* the tune to start now (the caller plays it and sets it back to 0) */
    int given;                         /* how many times it got happier in this scene */
    int points;                        /* and how many of them went into the game's own value (it may be as happy as it can be) */
    /* inside */
    uint32_t record, characters; uint8_t looked;      /* its record in the SRAM and the game's table of characters; record 0: not found */
    uint8_t sign, last_sign; uint32_t dice;/* what stands beside it now: hearts, sparkles or notes */
    uint8_t arrival;                   /* how it came last, counted from 1 (0: not yet): the next one is another */
    uint8_t phase, side, stroked, touched, greeted; int8_t reaction; uint8_t beat;
    uint32_t last_beat, last_touch, last_move, last_trill, calm_since, last_ms, stroked_ms, next_happy;
    int from_x, from_y;
    struct { int16_t x, y; uint8_t beats; } heart[5];
    uint8_t finish;                    /* its last big finish, counted as arrival is */
    MeetsPetSet set; int home_x, home_y, home_w, home_h; uint8_t home_mirrored;
    uint16_t raw[3][MPET_COLOURS], shown[3][MPET_COLOURS]; uint8_t known[3];
    uint32_t mark, beside[3][2], skull[2];      /* beside: two hearts, sparkles, notes */ uint8_t searched;
    uint16_t pose[MPET_ABOVE + 50][44]; int pose_w, pose_h;      /* with some rows above the body: tall hair reaches over it */
} MeetsPet;
int meets_pet_can(MeetsCore *c, MeetsPet *p);                                    /* MPET_NOT_HERE: not its room; MPET_CANNOT: asleep, ill, too young */
int meets_pet_start(MeetsCore *c, MeetsPet *p, uint32_t ms, uint32_t random);    /* 1: the scene is on */
int meets_pet_step(MeetsCore *c, MeetsPet *p, uint32_t ms, int down, int x, int y, int cancel);  /* x, y on the 128 x 128 picture; cancel 1: over at once, 2: it goes home */
#ifdef __cplusplus
}
#endif
#endif
