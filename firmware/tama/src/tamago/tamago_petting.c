/* See tamago_petting.h. */
#include "tamago_petting.h"
#include <string.h>
#include <stdlib.h>

/* Times as in the other two scenes: whole pictures only, each held for the game's own half second. */
#define BEAT        500u
#define FIRST_HAPPY 2000u
#define NEXT_HAPPY  3500u
#define MOST_HAPPY  4
#define STOPPED     2000u
#define NOBODY      7000u
#define MOVING      350u
#define TRILL       1000u
#define MOVED       5
#define GREETING    6       /* beats: calm and happy in turns, until it is stroked */
#define CYCLES(ms)  ((uint64_t)(ms) * (TG_CLOCK_HZ / 1000u))

/* A character's pictures stand one after another, in the same order for all of them (looked at in both ROMs, December 2026). */
enum { FRONT = 0, FRONT_2 = 1, GLAD = 4, BEHIND = 9, LYING = 12, SKIP = 15, WALK = 16, CLOSE_CALM = 17, CLOSE_HAPPY = 18 };

#define HUNGER    0x326        /* 0-5 hearts each, as the status screen shows them (both games) */
#define HAPPINESS 0x327

typedef struct { int w, h; uint32_t at; } Pic;
typedef struct { uint16_t count, mark, skull[2], beside[3][2]; } Signs;      /* beside: two hearts, sparkles, notes (0: the Tama-Go has no such pictures) */
static const Signs SIGNS[2] = { { 2757, 2607, { 2611, 2612 }, { { 2609, 2609 } } }, { 2408, 2025, { 2127, 2128 }, { { 2090, 2090 }, { 1992, 1992 }, { 2014, 2015 } } } };       /* Tama-Go, Friends */

static uint32_t window(const TamaGo *t, uint8_t bank, uint16_t a) { return (bank ? t->bank_base + (uint32_t)bank * 0x8000u : t->bank0_base) + (uint32_t)(a - 0x4000u); }
static uint8_t rom8(const TamaGo *t, uint32_t i) { return i < t->rom_len ? t->rom[i] : 0; }
static int find(const TamaGo *t, unsigned n, Pic *q)
{
    const uint32_t e = window(t, t->draw_bank, 0x4009) + 3u * n;
    const uint16_t a = (uint16_t)(rom8(t, e + 1) << 8 | rom8(t, e + 2));
    if (n >= SIGNS[t->model & 1].count || a < 0x4000 || a >= 0xC000) return 0;
    q->at = window(t, rom8(t, e), a); q->w = rom8(t, q->at); q->h = rom8(t, q->at + 1); q->at += 2;
    return q->w && q->w <= TG_LCD_W && q->h && q->h <= TG_LCD_H && q->at + (uint32_t)((q->w + 3) / 4 * q->h) <= t->rom_len;
}
static int dot(const TamaGo *t, const Pic *q, int x, int y) { return rom8(t, q->at + (uint32_t)(y * ((q->w + 3) / 4) + x / 4)) >> (6 - 2 * (x & 3)) & 3; }

static void put(const TamaGo *t, TamagoPet *p, unsigned n, int x, int y, int scale, int mirrored, int through)
{
    Pic q;
    if (!find(t, n, &q)) return;
    for (int r = 0; r < q.h * scale; r++) for (int k = 0; k < q.w * scale; k++) {
        const int sx = x + k, sy = y + r, v = dot(t, &q, mirrored ? q.w - 1 - k / scale : k / scale, r / scale);
        if (v != through && sx >= 0 && sx < TG_LCD_W && sy >= 0 && sy < TG_LCD_H) p->frame[sy * TG_LCD_W + sx] = (uint8_t)v;
    }
}
/* which rows of a picture have something in them: the first, and the one after the last */
static void rows(const TamaGo *t, const TamagoPet *p, unsigned n, int *top, int *bottom)
{
    Pic q; *top = 0; *bottom = 0;
    if (!find(t, n, &q)) return;
    int first = -1;
    for (int r = 0; r < q.h; r++) for (int k = 0; k < q.w; k++) if (dot(t, &q, k, r) != p->through) { if (first < 0) first = r; *bottom = r + 1; }
    if (first > 0) *top = first;
}

/* Whose picture is it? The walk and the two faces have sizes nothing else has: they are the 17th to 19th of a set. */
static int set_of(const TamaGo *t, unsigned n, TamagoPet *p)
{
    const int f = t->model == TG_MODEL_FRIENDS, walk = f ? 28 : 24, fw = f ? 40 : 32, fh = f ? 31 : 30;
    Pic a, b, c;
    for (int j = (int)n + WALK; j >= WALK && j >= (int)n - WALK; j--)
        if (find(t, (unsigned)j, &a) && a.w == walk && a.h == walk && find(t, (unsigned)j + 1, &b) && b.w == fw && b.h == fh && find(t, (unsigned)j + 2, &c) && c.w == fw && c.h == fh) {
            const unsigned set = (unsigned)(j - WALK), end = set + (f ? 31u : 33u);
            if (n < set || n >= end) return 0;
            p->set = (uint16_t)set; p->end = (uint16_t)end;
            return 1;
        }
    return 0;
}

int tg_pet_can(const TamaGo *t, TamagoPet *p)
{
    const Signs *s = &SIGNS[t->model & 1];
    if (!t->draw_at || t->model > TG_MODEL_FRIENDS || t->ram[0x22] != 2 || t->ram[0x24]) return TPET_NOT_HERE;
    const uint32_t table = window(t, t->draw_bank, 0x4007);
    if ((rom8(t, table) | rom8(t, table + 1) << 8) != s->count) return TPET_NOT_HERE;       /* another version of the ROM: its numbers are not known */
    int room = 0, body = -1, ill = 0;
    for (uint32_t i = t->draw_n > 16 ? t->draw_n - 16 : 0; i != t->draw_n; i++) {          /* the last picture of the room it drew, and what stands in it */
        const int k = (int)(i & 15); Pic q;
        if (t->cycles - t->draws[k].cycle > CYCLES(1300) || !find(t, t->draws[k].pic, &q)) continue;
        if (q.w == TG_LCD_W && q.h == TG_LCD_H && !t->draws[k].x && !t->draws[k].y) { room = 1; body = -1; ill = 0; }
        else if (t->draws[k].pic == s->skull[0] || t->draws[k].pic == s->skull[1]) ill = 1;
        else if (room && q.w <= 22 && q.h <= 20 && set_of(t, t->draws[k].pic, p)) body = k;
    }
    if (!room || body < 0) return TPET_NOT_HERE;
    Pic q, front;
    p->home_x = t->draws[body].x; p->home_y = t->draws[body].y; p->through = (uint8_t)(t->draws[body].how >> 4 & 3);
    find(t, t->draws[body].pic, &q); find(t, p->set, &front);
    if (ill || !t->ram[HUNGER] || t->draws[body].pic == p->set + LYING || q.w != front.w || q.h != front.h) return TPET_CANNOT;
    return TPET_CAN;
}

enum { MARK, COME, GLASS, JOY, LEAVE, AWAY };
/* How it comes, another way each time, as in app/petting.cpp. Not with its hands up: there is no such picture of it up close in these games. */
enum { WALKS, SKIPS, POPS_UP, STRAIGHT_OVER, ARRIVALS };
#define LEAN 2

/* The big finish, a beat each: what it does and the signs that come up with it (0 none, else 1 + the row of `beside`; MANY: four hearts). The
 * same ones as in app/petting.cpp; the Tama-Go has no notes and sparkles: hearts there, and not the second, which is nothing without them. */
enum { LEAP, LAND, LEAP_2, LAND_2, HOP_LEFT, HOP_RIGHT, GLAD_FACE };
enum { NONE, HEARTS, SPARKLES, NOTES, MANY };
enum { TWO_HOPS, NOTES_AND_SPARKLES, SIDE_TO_SIDE, MANY_HEARTS, FINISHES };
#define FINISH_BEATS 6
static const uint8_t FINISH[FINISHES][FINISH_BEATS][2] = {
    { { LEAP, HEARTS }, { LAND }, { LEAP_2, HEARTS }, { LAND_2 }, { GLAD_FACE, HEARTS }, { GLAD_FACE } },
    { { LEAP, NOTES }, { LAND }, { LEAP_2, SPARKLES }, { LAND_2 }, { GLAD_FACE, HEARTS }, { GLAD_FACE } },
    { { HOP_LEFT, NOTES }, { HOP_RIGHT }, { HOP_LEFT, NOTES }, { HOP_RIGHT }, { GLAD_FACE, HEARTS }, { GLAD_FACE } },
    { { LEAP, MANY }, { LAND }, { LEAP_2 }, { LAND_2 }, { GLAD_FACE }, { GLAD_FACE } },
};
/* one of n at random, any but the last one; both counted from 1, 0: there was none */
static uint8_t another(TamagoPet *p, uint8_t last, unsigned n)
{
    p->dice = p->dice * 1103515245u + 12345u;
    const unsigned r = p->dice >> 16;
    return (uint8_t)(1 + (last ? (last + r % (n - 1)) % n : r % n));
}

static void clear_hearts(TamagoPet *p) { memset(p->heart, 0, sizeof p->heart); }
static void step_hearts(TamagoPet *p) { for (int i = 0; i < 4; i++) if (p->heart[i].beats) { p->heart[i].beats--; p->heart[i].y -= 4; } }
static void pop(const TamaGo *t, TamagoPet *p, int sign, int y)
{
    Pic q; p->sign = (uint8_t)sign;
    p->heart[0].x = 0; p->heart[1].x = (int8_t)(TG_LCD_W - (find(t, SIGNS[t->model & 1].beside[sign][1], &q) && q.w > 8 ? q.w : 8));
    p->heart[0].y = p->heart[1].y = (int8_t)y; p->heart[0].beats = p->heart[1].beats = 3; p->heart[2].beats = p->heart[3].beats = 0;
}
/* hearts, sparkles or notes, any but the last ones; only hearts where the game has no others */
static void pop_reward(const TamaGo *t, TamagoPet *p, int y)
{
    p->last_sign = SIGNS[t->model & 1].beside[1][0] ? another(p, p->last_sign, 3) : 1;
    pop(t, p, p->last_sign - 1, y);
}
static void show(const TamaGo *t, TamagoPet *p, int pose, int x, int y, int scale, int mirrored)
{
    const Signs *s = &SIGNS[t->model & 1]; Pic q;
    memcpy(p->frame, p->room, sizeof p->frame);
    put(t, p, p->set + (unsigned)pose, x, y, scale, mirrored, p->through);
    for (int i = 0; i < 4; i++) if (p->heart[i].beats && find(t, s->beside[p->sign][i & 1], &q)) put(t, p, s->beside[p->sign][i & 1], p->heart[i].x, p->heart[i].y, 1, 0, dot(t, &q, 0, 0));
}
static void in_middle(const TamaGo *t, TamagoPet *p, int pose, int dx, int y, int mirrored)     /* y: from the bottom of the picture, down is more */
{
    Pic q; if (find(t, p->set + (unsigned)pose, &q)) show(t, p, pose, (TG_LCD_W - q.w) / 2 + dx, TG_LCD_H - q.h + y, 1, mirrored);
}
/* half way between its place in the room and the middle of the front, small as in the room */
static void half_way(const TamaGo *t, TamagoPet *p, int pose, int lift, int mirrored)
{
    Pic q; if (find(t, p->set + (unsigned)pose, &q)) show(t, p, pose, (p->home_x + (TG_LCD_W - q.w) / 2) / 2, TG_LCD_H - q.h - lift, 1, mirrored);
}
/* the one it comes up to the glass in, on one foot, nearer than in the room; it leaps for joy in it too */
static void walking(const TamaGo *t, TamagoPet *p, int up, int dx, int mirrored)
{
    int top, bottom; Pic q; rows(t, p, p->set + WALK, &top, &bottom); find(t, p->set + WALK, &q);
    in_middle(t, p, WALK, dx, q.h - bottom - (up ? 4 : 0), mirrored);
}

/* one of its room pictures at twice its size, up at the glass */
static void twice(const TamaGo *t, TamagoPet *p, int pose, int mirrored)
{
    Pic q; int top, bottom; rows(t, p, p->set + (unsigned)pose, &top, &bottom);
    if (find(t, p->set + (unsigned)pose, &q)) show(t, p, pose, (TG_LCD_W - 2 * q.w) / 2, (bottom - top) * 2 > TG_LCD_H ? 1 - top * 2 : TG_LCD_H - bottom * 2, 2, mirrored);
}

/* the last time the game drew it (it is left out of the picture then, its place is known): -1 = not since `since` */
static int last_seen(const TamaGo *t, const TamagoPet *p, uint64_t since)
{
    for (uint32_t i = t->draw_n; i && t->draw_n - i < 16; i--) {
        const int k = (int)((i - 1) & 15);
        if (t->draws[k].cycle < since) return -1;
        if (t->draws[k].pic >= p->set && t->draws[k].pic < p->end) return k;
    }
    return -1;
}

void tg_pet_stop(TamaGo *t) { t->draw_skip_lo = t->draw_skip_hi = 0; }

int tg_pet_start(TamaGo *t, TamagoPet *p, uint32_t ms, uint32_t random)
{
    if (tg_pet_can(t, p) != TPET_CAN) return 0;
    tg_render(t, p->room);                       /* it is still in this one: shown as it is, with the "!" */
    t->draw_skip_lo = p->set; t->draw_skip_hi = p->end; p->skip_from = t->cycles;
    p->phase = MARK; p->beat = p->greeted = 0; p->given = p->points = 0; p->reaction = -1; p->side = p->stroked = p->touched = p->clear = 0; p->stroked_ms = 0;
    p->last_move = p->last_trill = p->calm_since = 0; p->from_x = -1000; p->next_happy = FIRST_HAPPY + random % 3 * BEAT;
    p->last_ms = ms; p->last_beat = ms - BEAT; p->last_touch = ms; p->tune = 0;
    p->dice = random; p->arrival = another(p, p->arrival, ARRIVALS);
    clear_hearts(p);
    return 1;
}

/* The game's picture is the room without it once the game has drawn it anew (it does twice a second). */
static void look_at_room(TamaGo *t, TamagoPet *p)
{
    const int k = last_seen(t, p, p->skip_from);
    if (k < 0 || !t->draw_skip_hi || t->cycles - t->draws[k].cycle < CYCLES(30)) return;
    tg_render(t, p->room); p->clear = 1;
    if (p->phase >= LEAVE && !(p->phase == LEAVE && p->beat > 2)) { p->home_x = t->draws[k].x; p->home_y = t->draws[k].y; }      /* where the game has walked it by now (it waves in one place) */
}

static int next_beat(TamaGo *t, TamagoPet *p, uint32_t ms)
{
    int did = TPET_DREW;
    switch (p->phase) {
    case MARK: {
        const Signs *s = &SIGNS[t->model & 1]; Pic q, m;
        if (!p->beat) p->tune = TPET_TUNE_MARK;
        if (p->beat >= 2 && !p->clear) return p->beat++ > 4 ? TPET_OVER : 0;      /* the game has not drawn the room without it yet */
        if (p->beat >= 2) { p->phase = COME; p->beat = p->arrival - 1 == STRAIGHT_OVER ? 2 : 0; return next_beat(t, p, ms); }
        /* as it stands there at once, then in the middle of the room with its happy face, as soon as the room is there without it */
        const int pose = p->beat && p->clear ? GLAD : FRONT;
        int top, bottom, x = p->home_x; rows(t, p, p->set + (unsigned)pose, &top, &bottom);
        if (pose == GLAD) { if (find(t, p->set + GLAD, &q)) x = (TG_LCD_W - q.w) / 2; show(t, p, GLAD, x, p->home_y, 1, 0); }
        else memcpy(p->frame, p->room, sizeof p->frame);
        if (find(t, p->set, &q) && find(t, s->mark, &m)) put(t, p, s->mark, x + (q.w - m.w) / 2, p->home_y + top - m.h - 1 < 0 ? 0 : p->home_y + top - m.h - 1, 1, 0, dot(t, &m, 0, 0));
        p->beat++;
        break; }
    case COME:                                                                           /* it stands there, then comes nearer on one foot and the other */
        if (p->beat < 2 && p->arrival - 1 == SKIPS) { Pic q, f; if (find(t, p->set + SKIP, &q) && find(t, p->set, &f)) show(t, p, SKIP, (TG_LCD_W - q.w) / 2, p->home_y + f.h - q.h - (p->beat ? 0 : 2), 1, p->beat); }
        else if (p->beat >= 2 && p->arrival - 1 == POPS_UP) { p->tune = TPET_TUNE_STEP; in_middle(t, p, CLOSE_CALM, 0, p->beat == 2 ? 19 : 9, 0); }      /* from below the picture */
        else if (p->beat < 2) { Pic q; if (find(t, p->set, &q)) show(t, p, p->beat ? FRONT_2 : FRONT, (TG_LCD_W - q.w) / 2, p->home_y, 1, 0); }
        else { p->tune = TPET_TUNE_STEP; walking(t, p, 0, 0, p->beat == 3); }
        if (++p->beat == 4) { p->phase = GLASS; p->beat = 0; p->last_touch = ms; }
        break;
    case GLASS: {
        const Signs *s = &SIGNS[t->model & 1];
        if (p->beat && ms - p->last_touch >= NOBODY) goto leave;
        if (p->given && p->reaction < 0 && ms - p->last_move >= STOPPED && ms - p->calm_since >= STOPPED) goto leave;
        p->beat = 1; step_hearts(p); p->side = !p->side;
        if (p->touched) p->greeted = GREETING;
        if (p->greeted < GREETING) {
            if (p->greeted == 1) p->tune = TPET_TUNE_HAPPY;
            in_middle(t, p, p->greeted & 1 ? CLOSE_HAPPY : CLOSE_CALM, 0, 0, 0);
            p->greeted++;
            break;
        }
        if (p->reaction < 0 && p->stroked_ms >= p->next_happy) {
            p->next_happy += NEXT_HAPPY; p->given++; p->reaction = 0; did |= TPET_HAPPIER;
            if (p->given >= MOST_HAPPY) {
                if (t->ram[HAPPINESS] < 5) { t->ram[HAPPINESS]++; p->points++; }          /* the bar has five hearts: one for the whole scene */
                p->tune = TPET_TUNE_WIN; p->phase = JOY; p->beat = 0;
                const uint8_t last = p->finish;
                do p->finish = another(p, last, FINISHES); while (p->finish - 1 == NOTES_AND_SPARKLES && !s->beside[SPARKLES - 1][0]);
                if (p->finish - 1 == MANY_HEARTS && t->ram[HAPPINESS] < 5) { t->ram[HAPPINESS]++; p->points++; }      /* and one more */
                return next_beat(t, p, ms) | did;
            }
            p->tune = TPET_TUNE_HAPPIER;
        }
        if (p->reaction >= 0 && p->reaction < 3) {                                       /* up on the beep, down, up */
            const int up = !(p->reaction & 1);
            if (!p->reaction) pop_reward(t, p, 8);
            in_middle(t, p, up ? CLOSE_HAPPY : CLOSE_CALM, 0, up ? 0 : 2, 0);
            p->reaction++;
        } else {
            if (p->reaction >= 0) { p->last_trill = ms - TRILL + BEAT / 2; p->calm_since = ms; }      /* its reaction is just over */
            p->reaction = -1;
            in_middle(t, p, CLOSE_CALM, p->stroked ? p->from_x < 64 ? -LEAN : LEAN : 0, !p->stroked && p->side, 0);
        }
        p->stroked = 0;
        break; }
    case JOY: {
        const uint8_t *now = FINISH[p->finish - 1][p->beat]; const int what = now[0], signs = now[1];
        step_hearts(p);
        if (signs) pop(t, p, signs == MANY || !SIGNS[t->model & 1].beside[signs - 1][0] ? 0 : signs - 1, what == GLAD_FACE ? 8 : 6);
        if (signs == MANY) for (int i = 2; i < 4; i++) { p->heart[i] = p->heart[i - 2]; p->heart[i].y += 12; }
        switch (what) {
        case LEAP: case LEAP_2: walking(t, p, 1, 0, what == LEAP_2); break;
        case LAND: case LAND_2: walking(t, p, 0, 0, what == LAND_2); break;
        case HOP_LEFT: walking(t, p, 1, -5, 0); break;
        case HOP_RIGHT: walking(t, p, 0, 5, 1); break;
        default: in_middle(t, p, CLOSE_HAPPY, 0, 0, 0);
        }
        if (++p->beat == FINISH_BEATS) { p->phase = LEAVE; p->beat = 0; clear_hearts(p); }
        break; }
    leave:
        p->phase = LEAVE; p->beat = 0; clear_hearts(p);
        /* fall through */
    case LEAVE: {                                                                        /* it turns its back, is home in two steps and waves */
        if (p->beat >= 6) return TPET_OVER;
        if (p->beat < 3) p->tune = TPET_TUNE_STEP;
        if (!p->beat) twice(t, p, BEHIND, 0);
        else if (p->beat == 1) half_way(t, p, BEHIND, 1, 1);
        else show(t, p, p->beat == 2 ? BEHIND : p->beat == 4 ? FRONT : GLAD, p->home_x, p->home_y, 1, 0);
        if (p->beat == 5) tg_pet_stop(t);                                                /* the game draws it again while this one stands */
        p->beat++;
        break; }
    }
    return did;
}

int tg_pet_step(TamaGo *t, TamagoPet *p, uint32_t ms, int down, int x, int y, int cancel)
{
    if (t->ram[0x22] != 2 || last_seen(t, p, t->cycles > CYCLES(1600) ? t->cycles - CYCLES(1600) : 0) < 0) { tg_pet_stop(t); p->tune = 0; return TPET_OVER; }   /* the game went on to something else */
    look_at_room(t, p);
    if (cancel == 1 && p->phase != AWAY) {                 /* at home at once; over when the game has drawn it again */
        p->phase = AWAY; p->tune = 0; p->skip_from = t->cycles; clear_hearts(p); tg_pet_stop(t);
        if (p->clear) show(t, p, FRONT, p->home_x, p->home_y, 1, 0);
        else memcpy(p->frame, p->room, sizeof p->frame);
        return TPET_DREW;
    }
    if (p->phase == AWAY) { const int k = last_seen(t, p, p->skip_from); return k >= 0 && t->cycles - t->draws[k].cycle >= CYCLES(30) ? TPET_OVER : 0; }
    if (cancel && p->phase == GLASS) { p->phase = LEAVE; p->beat = 0; clear_hearts(p); }
    if (p->phase == GLASS) {
        if (down) {
            p->last_touch = ms;
            if (abs(x - p->from_x) + abs(y - p->from_y) >= MOVED) { if (p->from_x >= 0) { p->last_move = ms; p->touched = 1; } p->from_x = x; p->from_y = y; }
        }
        if (p->touched && ms - p->last_move < MOVING) {
            p->stroked = 1; p->stroked_ms += ms - p->last_ms;
            if (p->reaction < 0 && ms - p->last_trill >= TRILL) { p->last_trill = ms; p->tune = TPET_TUNE_STROKE; }
        }
    }
    p->last_ms = ms;
    if (ms - p->last_beat < BEAT) return 0;
    p->last_beat += BEAT; if (ms - p->last_beat >= BEAT) p->last_beat = ms;
    return next_beat(t, p, ms);
}
