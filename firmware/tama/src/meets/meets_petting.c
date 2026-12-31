#include "../flavor.h"
#if TAMA_HAS_MEETS   /* the whole file: see flavor.h */
#include "meets_petting.h"
#include <stdlib.h>
#include <string.h>

/* The game's own pace: everything in the room moves every 500 ms, and so does everything here (whole pictures, held for a beat). */
#define BEAT 500u
#define FIRST_HAPPY 2000u              /* so much stroking (time in which the finger moves) until the first beep, then every NEXT_HAPPY */
#define NEXT_HAPPY 3500u
#define MOST_HAPPY 4
#define STOPPED 2000u                  /* not stroked for this long after a beep: it goes home */
#define NOBODY 7000u                   /* never touched for this long: it goes home */
#define MOVING 350u
#define MOVED 2                        /* picture pixels */
#define TRILL 840u
#define GREETING 6                     /* beats: calm and happy in turns, until it is stroked */
#define ROM_AT 0x20000000u
#define BIG_W 44
#define BIG_H 50
#define SMALL_W 30
#define SMALL_H 36

static uint8_t b8(MeetsCore *c, uint32_t a) { return (uint8_t)(meets_rd32(c, a & ~3u) >> (8 * (a & 3))); }
static uint32_t b32(MeetsCore *c, uint32_t a) { return b8(c, a) | (uint32_t)b8(c, a + 1) << 8 | (uint32_t)b8(c, a + 2) << 16 | (uint32_t)b8(c, a + 3) << 24; }

/* ---- pictures: width, height, colours, 0, 01 FF, the colours (two bytes each, blue in the top bits), then the pixels, 4 bits each, the left one low */
static int is_picture(MeetsCore *c, uint32_t a, int w, int h)
{
    if ((a >> 24) != 0x20 || (a & 0xFFFFFFu) > MEETS_ROM_SIZE - 64) return 0;
    const int n = b8(c, a + 2);
    return b8(c, a) == w && b8(c, a + 1) == h && n >= 1 && n <= 16 && b8(c, a + 4) == 1 && b8(c, a + 5) == 0xFF && b8(c, a + 6) == 7 && b8(c, a + 7) == 0xE0;
}
static int texel(MeetsCore *c, uint32_t a, int x, int y)
{
    const int w = b8(c, a), n = b8(c, a + 2);
    const uint8_t v = b8(c, a + 6 + 2 * n + (w >> 1) * y + (x >> 1));
    return x & 1 ? v >> 4 : v & 15;
}
static uint16_t raw_colour(MeetsCore *c, uint32_t a, int i) { return (uint16_t)(b8(c, a + 6 + 2 * i) << 8 | b8(c, a + 7 + 2 * i)); }
static uint16_t colour(MeetsCore *c, uint32_t a, int i)      /* RGB565, never 0 (0 = nothing there) */
{
    const uint16_t v = raw_colour(c, a, i), r = (uint16_t)((v & 31) << 11 | (v & 0x7E0) | v >> 11);
    return r ? r : 0x0020;
}

/* ---- its pictures ----
 * An adult is put together of layers. The firmware keeps its set in the save area: a table of offsets from the fifth word on, 51 pictures in
 * this order: 9 big bodies, 4 small, 1 lying, 15 big eyes, 3 small, 1 lying, 7 big hair, 3 small, 1 lying, 4 big things it has, 3 small.
 * One without a thing (or hair) has an empty picture there, of the one colour that is not drawn.
 * A body carries three coloured dots: the middle of the hair (001F), the eyes (07FF) and the thing it has (F800) go there.
 * A teen is in one piece, in the ROM: the same 9 big bodies and 4 small ones, last one first, one after the other. */
enum { CALM = 0, HAPPY = 1, WALK = 4, SKIP = 5, SIDE = 8, SMALL_CALM = 0, SMALL_WALK = 2, SMALL_SKIP = 3 /* of the small ones */ };
static const uint8_t EYES[MPET_BIG_POSES] = {14, 17, 15, 14, 25, 25, 25, 25, 28}, HAIR[MPET_BIG_POSES] = {33, 34, 35, 36, 37, 38, 38, 38, 39},
                     HAS[MPET_BIG_POSES] = {44, 44, 45, 44, 46, 46, 46, 46, 47};
static const uint8_t SMALL_EYES[4] = {29, 29, 31, 31}, SMALL_HAIR[4] = {40, 41, 42, 42}, SMALL_HAS[4] = {48, 49, 50, 50};
static uint32_t in_set(MeetsCore *c, const MeetsPetSet *s, int i) { return s->base + b32(c, s->base + 16 + 4 * (uint32_t)i); }

static uint32_t after(MeetsCore *c, uint32_t a) { return a + ((6u + 2u * b8(c, a + 2) + (uint32_t)(b8(c, a) >> 1) * b8(c, a + 1) + 3u) & ~3u); }
static int find_set(MeetsCore *c, uint32_t img, MeetsPetSet *s)
{
    memset(s, 0, sizeof *s);
    s->base = img & ~0x7FFFu;
    if (b32(c, s->base) == 0x100 && b32(c, s->base + 16) < 0x8000) {
        static const uint8_t SHAPE[][3] = {{0, 44, 50}, {8, 44, 50}, {9, 30, 36}, {14, 44, 16}, {28, 44, 16}, {29, 30, 10}, {33, 44, 38}, {39, 44, 38}, {40, 30, 26}, {44, 44, 26}, {48, 30, 18}, {50, 30, 18}};
        for (unsigned i = 0; i < sizeof SHAPE / sizeof SHAPE[0]; i++) if (!is_picture(c, in_set(c, s, SHAPE[i][0]), SHAPE[i][1], SHAPE[i][2])) return 0;
        for (int i = 0; i < MPET_BIG_POSES; i++) s->big[i] = in_set(c, s, i);
        for (int i = 0; i < 4; i++) s->small_[i] = in_set(c, s, 9 + i);
        s->layered = 1; return 1;
    }
    /* on from the picture that is up now to the last of the nine big ones, noting them on the way */
    uint32_t last[13]; int n = 0;
    for (uint32_t a = img; n < 13 && (is_picture(c, a, SMALL_W, SMALL_H) || is_picture(c, a, BIG_W, BIG_H)); a = after(c, a)) last[n++] = a;
    if (!n || !is_picture(c, last[n - 1], BIG_W, BIG_H)) return 0;
    /* those before it: a picture's length depends on its colours, so each possible one is tried */
    uint32_t a = last[n - 1]; uint32_t back[13]; int m = 0; back[m++] = a;
    while (m < 13) {
        uint32_t found = 0;
        for (int big = 1; big >= 0 && !found; big--)
            for (int k = 2; k <= 16 && !found; k++) {
                const uint32_t len = (6u + 2u * (uint32_t)k + (big ? BIG_W / 2 * BIG_H : SMALL_W / 2 * SMALL_H) + 3u) & ~3u;
                if (is_picture(c, a - len, big ? BIG_W : SMALL_W, big ? BIG_H : SMALL_H) && after(c, a - len) == a) found = a - len;
            }
        if (!found) break;
        back[m++] = a = found;
    }
    if (m < 13) return 0;
    for (int i = 0; i < 13; i++) if (!is_picture(c, back[i], i < 9 ? BIG_W : SMALL_W, i < 9 ? BIG_H : SMALL_H)) return 0;
    for (int i = 0; i < MPET_BIG_POSES; i++) s->big[i] = back[i];
    for (int i = 0; i < 4; i++) s->small_[i] = back[9 + i];
    return 1;
}

/* Its colours. Some of a picture's colours stand for "its skin", "its hair", "a lighter one of that": the game puts the inherited ones in when
 * it loads the picture. They are learned from its pictures on the screen now, each kind of layer by itself. */
enum { BODY, HAIRS, THING, KINDS };
typedef struct { uint32_t at, img; int x, y, w, h; uint16_t fl, pal; } Rec;
static void learn_colours(MeetsCore *c, MeetsPet *p, const Rec *r, int kind)
{
    const uint32_t k = c->fw->layout ? 4u : 8u;
    for (int i = 1; i < b8(c, r->img + 2) && i < 16; i++) {
        const uint16_t raw = raw_colour(c, r->img, i); int at = 0;
        if (raw == 0x001F || raw == 0x07FF || raw == 0xF800) continue;      /* (a dot: see layer) */
        const uint32_t q = (uint32_t)r->pal + (uint32_t)i + k;
        const uint16_t v = (uint16_t)((b8(c, c->fw->pal_r + q) >> 3) << 11 | (b8(c, c->fw->pal_g + q) >> 2) << 5 | b8(c, c->fw->pal_b + q) >> 3);
        while (at < p->known[kind] && p->raw[kind][at] != raw) at++;
        if (at == MPET_COLOURS) continue;
        if (at == p->known[kind]) p->known[kind]++;
        p->raw[kind][at] = raw; p->shown[kind][at] = v ? v : 0x0020;
    }
}
static uint16_t its_colour(MeetsCore *c, const MeetsPet *p, uint32_t a, int i, int kind)
{
    const uint16_t raw = raw_colour(c, a, i);
    if (kind < KINDS) for (int k = 0; k < p->known[kind]; k++) if (p->raw[kind][k] == raw) return p->shown[kind][k];
    return colour(c, a, i);
}

/* One picture into p->pose, its middle at (mx, my). The marks in a body's first row and its dots are not part of the drawing: a dot takes the colour beside it. */
static void layer(MeetsCore *c, MeetsPet *p, uint32_t a, int mx, int my, int kind, int dot[3][2])
{
    const int body = kind == BODY, w = b8(c, a), h = b8(c, a + 1), x0 = mx - w / 2, y0 = my - h / 2;
    uint16_t pal[16]; int8_t mark[16];
    for (int i = 0; i < 16; i++) {
        const int real = i < b8(c, a + 2);
        const uint16_t v = real ? raw_colour(c, a, i) : 0;
        pal[i] = real ? its_colour(c, p, a, i, kind) : 0; mark[i] = (int8_t)(!body || !real || !i ? -1 : v == 0x001F ? 0 : v == 0x07FF ? 1 : v == 0xF800 ? 2 : -1);
    }
    for (int y = 0; y < h; y++)
        for (int x = 0, before = 0; x < w; x++) {
            int v = texel(c, a, x, y);
            if (body && !y && x <= 4) v = 0;
            if (v && mark[v] >= 0) { if (dot && dot[mark[v]][0] < 0) { dot[mark[v]][0] = x; dot[mark[v]][1] = y; } v = before; }
            before = v;
            const int px = x0 + x, py = y0 + y;
            if (v && px >= 0 && px < p->pose_w && py >= -MPET_ABOVE && py < p->pose_h) p->pose[MPET_ABOVE + py][px] = pal[v];
        }
}
static void load_pose(MeetsCore *c, MeetsPet *p, int pose, int small_)
{
    const uint32_t body = small_ ? p->set.small_[pose] : p->set.big[pose];
    int dot[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}};
    p->pose_w = small_ ? SMALL_W : BIG_W; p->pose_h = small_ ? SMALL_H : BIG_H; memset(p->pose, 0, sizeof p->pose);
    if (!p->set.layered) { layer(c, p, body, p->pose_w / 2, p->pose_h / 2, BODY, dot); return; }
    layer(c, p, body, p->pose_w / 2, p->pose_h / 2, BODY, dot);      /* (where the dots are) */
    memset(p->pose, 0, sizeof p->pose);
    if (dot[2][0] >= 0) layer(c, p, in_set(c, &p->set, small_ ? SMALL_HAS[pose] : HAS[pose]), dot[2][0], dot[2][1], THING, NULL);
    layer(c, p, body, p->pose_w / 2, p->pose_h / 2, BODY, NULL);
    if (dot[0][0] >= 0) layer(c, p, in_set(c, &p->set, small_ ? SMALL_HAIR[pose] : HAIR[pose]), dot[0][0], dot[0][1], HAIRS, NULL);
    if (dot[1][0] >= 0) layer(c, p, in_set(c, &p->set, small_ ? SMALL_EYES[pose] : EYES[pose]), dot[1][0], dot[1][1], KINDS, NULL);
}

static void dot_at(MeetsPet *p, int x, int y, uint16_t v) { if (x >= 0 && x < 128 && y >= 0 && y < 128) p->frame[y * 128 + x] = v; }
static void put_pose(MeetsPet *p, int x, int y, int scale, int mirrored)
{
    for (int py = -MPET_ABOVE * scale; py < p->pose_h * scale; py++)
        for (int px = 0; px < p->pose_w * scale; px++) {
            const int sx = px / scale; const uint16_t v = p->pose[(py + MPET_ABOVE * scale) / scale][mirrored ? p->pose_w - 1 - sx : sx];
            if (v) dot_at(p, x + px, y + py, v);
        }
}
static void put_picture(MeetsCore *c, MeetsPet *p, uint32_t a, int x, int y)
{
    if (!a) return;
    for (int py = 0; py < b8(c, a + 1); py++)
        for (int px = 0; px < b8(c, a); px++) { const int v = texel(c, a, px, py); if (v) dot_at(p, x + px, y + py, colour(c, a, v)); }
}

/* The game's 16 x 16 signs are in another place in every build: found once, by what they look like (a hash of the whole picture). */
static uint32_t hash(MeetsCore *c, uint32_t a, int n) { uint32_t h = 2166136261u; for (int i = 0; i < n; i++) h = (h ^ b8(c, a + (uint32_t)i)) * 16777619u; return h; }
#include "meets_petting_signs.h"
static void find_signs(MeetsCore *c, MeetsPet *p)
{
    if (p->searched) return;
    p->searched = 1;
    int left = 7;
    for (uint32_t a = ROM_AT + 0x400000u; left && a < ROM_AT + 0x480000u; a += 4) {
        if ((meets_rd32(c, a) & 0xFFFFu) != 0x1010u || !is_picture(c, a, 16, 16)) continue;
        const uint32_t h = hash(c, a, 6 + 2 * b8(c, a + 2) + 128);
        if (h == SIGN_HEART && !p->beside[0][0]) { p->beside[0][0] = p->beside[0][1] = a; left--; }
        else if (h == SIGN_SPARKLE && !p->beside[1][0]) { p->beside[1][0] = p->beside[1][1] = a; left--; }
        else if (h == SIGN_NOTE && !p->beside[2][0]) { p->beside[2][0] = a; left--; }
        else if (h == SIGN_NOTE_2 && !p->beside[2][1]) { p->beside[2][1] = a; left--; }
        else if (h == SIGN_MARK && !p->mark) { p->mark = a; left--; }
        else if (h == SIGN_SKULL && !p->skull[0]) { p->skull[0] = a; left--; }
        else if (h == SIGN_BIG_SKULL && !p->skull[1]) { p->skull[1] = a; left--; }
    }
}

/* ---- the game's object table ---- */
#define OBJECTS_MOST 48
static int rec_get(MeetsCore *c, int i, Rec *r)
{
    const uint32_t sh = c->fw->layout ? 4u : 0u, rec = c->fw->objt + 20u * (uint32_t)i;
    if (i >= b8(c, c->fw->objt + 8 - sh) || i >= OBJECTS_MOST) return 0;
    r->at = rec + 0xC - sh; r->img = b32(c, r->at);
    const uint32_t xy = b32(c, rec + 0x10 - sh), wh = b32(c, rec + 0x14 - sh);
    r->x = (int16_t)xy; r->y = (int16_t)(xy >> 16); r->w = wh & 0xFF; r->h = wh >> 8 & 0xFF; r->pal = (uint16_t)b32(c, rec + 0x18 - sh); r->fl = (uint16_t)(b32(c, rec + 0x18 - sh) >> 16);
    return 1;
}
/* Its room, and no other screen, has the four places for droppings in a row in the table. */
static int in_room(MeetsCore *c)
{
    static const uint8_t Y[4] = {99, 83, 67, 51}; Rec r; int k = 0;
    for (int i = 0; rec_get(c, i, &r); i++) { k = r.x == 104 && r.y == Y[k] ? k + 1 : r.x == 104 && r.y == Y[0] ? 1 : 0; if (k == 4) return 1; }
    return 0;
}
static int body_of(MeetsCore *c, MeetsPet *p, Rec *out)
{
    Rec r;
    for (int i = 0; rec_get(c, i, &r); i++) {
        if (!r.img || (r.fl & 0x4000 && !c->fw->layout) || !((r.w == SMALL_W && r.h == SMALL_H) || (r.w == BIG_W && r.h == BIG_H)) || !is_picture(c, r.img, r.w, r.h)) continue;
        MeetsPetSet s;                                     /* p->set stays as it is when this is no picture of its set */
        if (!find_set(c, r.img, &s)) continue;
        p->set = s; *out = r; return i + 1;
    }
    return 0;
}

int meets_pet_can(MeetsCore *c, MeetsPet *p)
{
    if (!c->fw || !c->fw->objt || !c->fw->fbptr || !c->fw->pal_r || c->powered_off || !in_room(c)) return MPET_NOT_HERE;
    Rec r; find_signs(c, p);
    for (int i = 0; rec_get(c, i, &r); i++) if (r.img && (r.img == p->skull[0] || r.img == p->skull[1])) return MPET_CANNOT;
    return body_of(c, p, &r) ? MPET_CAN : MPET_CANNOT;
}

static void learn(MeetsCore *c, MeetsPet *p)
{
    MeetsPetSet *s = &p->set; Rec r; int its_x = -1000;
    for (int i = 0; rec_get(c, i, &r); i++) {
        if (!r.img) continue;
        int n = 0;
        if (s->layered) { if (r.img < s->base || r.img >= s->base + 0x8000u) continue; while (n < 51 && in_set(c, s, n) != r.img) n++; }
        else { while (n < 13 && (n < 9 ? s->big[n] : s->small_[n - 9]) != r.img) n++; if (n == 13) continue; }
        if (n < 14 && its_x == -1000) its_x = r.x;
        if (s->layered && its_x != -1000 && r.x != its_x) continue;      /* twins: the same pictures in other colours; the first one comes (body_of) */
        if (n < 14) learn_colours(c, p, &r, BODY);
        else if (n >= 33 && n <= 43) learn_colours(c, p, &r, HAIRS);
        else if (n >= 44 && n < 51) learn_colours(c, p, &r, THING);
    }
}

/* The room without it, and without what it is saying (the speech bubble, 92 x 25, and the letters in it: they would hang there all the while): the
 * game's own renderer draws it once more, with those records empty. Nothing of that stays in the game. */
static void draw_room(MeetsCore *c, MeetsPet *p, int body, const Rec *b)
{
    uint32_t kept[OBJECTS_MOST]; Rec r; int n = 0;
    uint16_t *fb = (uint16_t *)(c->sram + ((b32(c, c->fw->fbptr) - MEETS_SRAM_BASE) & (MEETS_SRAM_SIZE - 1)));
    const uint64_t px0 = c->hle_px[0], px1 = c->hle_px[1], it = c->hle_iter;
    Rec say; int says = 0;                                  /* the bubble's place in the table: its letters come after it */
    for (int i = body + 1; !says && rec_get(c, i, &say); i++) if (say.img && say.w == 92 && say.h == 25) says = i;
    for (; rec_get(c, n, &r); n++) {
        kept[n] = r.img;
        const int its = n == body || (n >= body - 1 && n <= body + 4 && r.x == b->x && r.img)
                        || (says && n >= says && r.img && r.x >= say.x && r.x < say.x + 92 && r.y >= say.y && r.y < say.y + 25);
        if (its) memset(c->sram + (r.at - MEETS_SRAM_BASE), 0, 4);
    }
    memcpy(p->frame, fb, 32768);
    meets_hle_fill_pal(c, 0, 127, 0, 127);
    memcpy(p->room, fb, 32768); memcpy(fb, p->frame, 32768);
    for (int i = 0; i < n; i++) { rec_get(c, i, &r); memcpy(c->sram + (r.at - MEETS_SRAM_BASE), &kept[i], 4); }
    c->hle_px[0] = px0; c->hle_px[1] = px1; c->hle_iter = it;
}

/* How happy it is: a byte in the Tamagotchi's record in the SRAM, what the HAPPY bar shows (a snack is +1). The game has a routine that adds to it (in
 * the English v058 at 155654, instruction for instruction the same in all nine versions there are); it names the record, and the table of the
 * characters. Looked for once: some 30 ms. */
static uint32_t literal(MeetsCore *c, uint32_t at) { return b32(c, ((at + 4) & ~3u) + 4u * b8(c, at)); }      /* what an "ldr rN,=..." at `at` loads */
static void find_record(MeetsCore *c, MeetsPet *p)
{
    static const uint8_t PIECES[][3] = { { 0x0A, 0x52, 0x23 }, { 0x0E, 0xD3, 0x5C }, { 0x1A, 0x02, 0x30 }, { 0x38, 0xE4, 0x33 }, { 0x40, 0x5B, 0x7D } };
    p->looked = 1;
    for (uint32_t g = 0x10; g < 0x20; g++) {
        const uint8_t *rom = c->rom[g];
        for (uint32_t i = PIECES[0][0]; rom && i < MEETS_GRAN_SIZE; i += 2) {
            if (rom[i] != PIECES[0][1] || rom[i + 1] != PIECES[0][2]) continue;
            const uint32_t start = ROM_AT + (g << MEETS_GRAN_SHIFT) + i - PIECES[0][0];
            unsigned n = 1;
            while (n < 5 && b8(c, start + PIECES[n][0]) == PIECES[n][1] && b8(c, start + PIECES[n][0] + 1) == PIECES[n][2]) n++;
            if (n < 5) continue;
            const uint32_t record = literal(c, start + 0x0C);
            if (record < MEETS_SRAM_BASE || record >= MEETS_SRAM_BASE + MEETS_SRAM_SIZE - 0x100) return;
            p->record = record; p->characters = literal(c, start + 0x3C);
            return;
        }
    }
}
/* One more, as that routine does it. Until it is an adult the most is 30, then 100. Returns 1 when it went up. */
static int happier(MeetsCore *c, const MeetsPet *p)
{
    enum { MINUTES = 0x00, CHARACTER = 0x02, CALLS = 0x0C, UNHAPPY = 2, HAPPINESS = 0x11, FALLS_IN = 0x12, CALLED_FOR = 0x13, WAIT = 0x3C, NEXT_WAIT = 0x3E, STAGE = 0x52, NEGLECTED = 0x91 };
    if (!p->record) return 0;
    uint8_t *r = c->sram + (p->record - MEETS_SRAM_BASE);
    if (!r[STAGE] || r[HAPPINESS] >= (r[STAGE] <= 3 ? 30 : 100)) return 0;
    if (r[CALLS] & UNHAPPY) {                             /* it was calling because it is unhappy: no longer */
        if (r[WAIT] > 0x48 || r[WAIT + 1]) { r[WAIT] = r[NEXT_WAIT]; r[WAIT + 1] = r[NEXT_WAIT + 1]; }
        r[CALLS] &= (uint8_t)~UNHAPPY;
    }
    r[CALLED_FOR] = 0;
    if ((r[MINUTES] | r[MINUTES + 1] << 8) <= 5000 && !r[FALLS_IN])      /* nothing left to fall: now there is again */
        r[FALLS_IN] = b8(c, p->characters + 0xE4u * (r[CHARACTER] | (uint32_t)r[CHARACTER + 1] << 8) + 0x15);
    r[NEGLECTED] = 0;
    r[HAPPINESS]++;
    return 1;
}

/* ---- the scene ---- */
enum { MARK, COME, GLASS, JOY, LEAVE };
enum { WALKS, HANDS_UP, SKIPS, POPS_UP, STRAIGHT_OVER, ARRIVALS };      /* how it comes, another way each time, as in app/petting.cpp */
#define LEAN 5
#define GLASS_X 20                     /* 44 wide, at twice its size, in the middle */
#define GLASS_Y 40                     /* up against the glass: its feet are below the picture */
#define FLOOR_Y 28                     /* standing there, all of it in the picture */
#define DUCK 5
#define JUMP 8

/* The big finish, a beat each: the picture, mirrored or not, how high it hops and the signs that come up with it (0 none, else 1 + the row of
 * `beside`; MANY: five hearts). The same ones as in app/petting.cpp. */
enum { NONE, HEARTS, SPARKLES, NOTES, MANY };
enum { TWO_HOPS, NOTES_AND_SPARKLES, SIDE_TO_SIDE, MANY_HEARTS, FINISHES };
#define FINISH_BEATS 6
static const uint8_t FINISH[FINISHES][FINISH_BEATS][4] = {
    { { HAPPY, 0, JUMP, HEARTS }, { CALM }, { HAPPY, 0, JUMP, HEARTS }, { CALM }, { HAPPY }, { HAPPY } },
    { { HAPPY, 0, JUMP, NOTES }, { CALM }, { HAPPY, 0, JUMP, SPARKLES }, { CALM }, { HAPPY, 0, 0, HEARTS }, { HAPPY } },
    { { SKIP, 0, 4, NOTES }, { SKIP, 1 }, { SKIP, 0, 4, NOTES }, { SKIP, 1 }, { HAPPY, 0, 0, HEARTS }, { HAPPY } },
    { { HAPPY, 0, JUMP, MANY }, { CALM }, { HAPPY, 0, JUMP }, { CALM }, { HAPPY }, { HAPPY } },
};
/* one of n at random, any but the last one; both counted from 1, 0: there was none */
static uint8_t another(MeetsPet *p, uint8_t last, unsigned n)
{
    p->dice = p->dice * 1103515245u + 12345u;
    const unsigned r = p->dice >> 16;
    return (uint8_t)(1 + (last ? (last + r % (n - 1)) % n : r % n));
}

static void clear_hearts(MeetsPet *p) { for (int i = 0; i < 5; i++) p->heart[i].beats = 0; }
static void step_hearts(MeetsPet *p) { for (int i = 0; i < 5; i++) if (p->heart[i].beats) { p->heart[i].beats--; p->heart[i].y -= 6; } }
static void pop(MeetsPet *p, int signs, int x, int y)      /* one on either side of its head, as it stands there now */
{
    int left = BIG_W, right = 0, top = -1;
    for (int r = 0; r < BIG_H && (top < 0 || r < top + 14); r++)
        for (int k = 0; k < BIG_W; k++) if (p->pose[MPET_ABOVE + r][k]) { if (top < 0) top = r; if (k < left) left = k; if (k > right) right = k; }
    clear_hearts(p); p->sign = (uint8_t)(signs == MANY || !p->beside[signs - 1][0] || !p->beside[signs - 1][1] ? 0 : signs - 1);      /* (hearts where a build has no others) */
    int l = x + left * 2 - 15, rr = x + right * 2 + 1; if (l < 0) l = 0; if (rr > 112) rr = 112;
    p->heart[0].x = (int16_t)l; p->heart[1].x = (int16_t)rr;
    p->heart[0].y = p->heart[1].y = (int16_t)(y + top * 2 + 4); p->heart[0].beats = p->heart[1].beats = 3;
    if (signs != MANY) return;
    p->heart[2] = p->heart[0]; p->heart[3] = p->heart[1]; p->heart[4] = p->heart[0];
    p->heart[2].y += 26; p->heart[3].y += 26; p->heart[4].x = (int16_t)(x + left + right - 7); p->heart[4].y -= 14;
}
static void show(MeetsCore *c, MeetsPet *p, int x, int y, int scale, int mirrored)
{
    memcpy(p->frame, p->room, 32768);
    put_pose(p, x, y, scale, mirrored);
    for (int i = 0; i < 5; i++) if (p->heart[i].beats) put_picture(c, p, p->beside[p->sign][i & 1], p->heart[i].x, p->heart[i].y);
}
/* A step on the floor at its big size: `n` of `of` on the way from where it stood in the room to the glass */
static void on_floor(MeetsCore *c, MeetsPet *p, int pose, int n, int of, int lift, int mirrored)
{
    const int hx = p->home_x + p->home_w / 2, hy = p->home_y + p->home_h;
    load_pose(c, p, pose, 0);
    show(c, p, hx + (64 - hx) * n / of - BIG_W / 2, hy + (122 - hy) * n / of - BIG_H - lift, 1, mirrored);
}

/* Standing in the middle of the room, as big as it is there */
static void in_middle(MeetsCore *c, MeetsPet *p, int pose, int small_pose, int lift, int mirrored)
{
    const int small_ = p->home_w == SMALL_W;
    load_pose(c, p, small_ ? small_pose : pose, small_);
    show(c, p, 64 - p->home_w / 2, p->home_y - lift, 1, mirrored);
}

int meets_pet_start(MeetsCore *c, MeetsPet *p, uint32_t ms, uint32_t random)
{
    Rec b;
    if (meets_pet_can(c, p) != MPET_CAN) return 0;
    if (!p->looked) find_record(c, p);
    const int body = body_of(c, p, &b) - 1;
    p->home_x = b.x; p->home_y = b.y; p->home_w = b.w; p->home_h = b.h; p->home_mirrored = (b.fl & 0x10) != 0;
    memset(p->known, 0, sizeof p->known); learn(c, p);
    draw_room(c, p, body, &b);
    p->phase = MARK; p->beat = 0; p->given = p->points = 0; p->reaction = -1; p->side = p->stroked = p->touched = 0; p->stroked_ms = 0; p->last_move = p->last_trill = p->calm_since = 0;
    p->from_x = -1000; p->next_happy = FIRST_HAPPY + random % 3 * BEAT; p->last_ms = ms; p->last_beat = ms - BEAT; p->last_touch = ms; p->tune = 0; p->greeted = 0;
    p->dice = random; p->arrival = another(p, p->arrival, ARRIVALS);
    clear_hearts(p);
    return 1;
}

static int next_beat(MeetsCore *c, MeetsPet *p, uint32_t ms)
{
    int did = MPET_DREW;
    switch (p->phase) {
    case MARK:
        if (!p->beat) p->tune = MPET_TUNE_MARK;
        load_pose(c, p, p->home_w == SMALL_W ? SMALL_CALM : CALM, p->home_w == SMALL_W);
        show(c, p, p->home_x, p->home_y, 1, p->home_mirrored);
        put_picture(c, p, p->mark, p->home_x + p->home_w / 2 - 8, p->home_y - (p->home_w == SMALL_W ? 12 : 6));
        p->phase = COME; p->beat = p->arrival - 1 == STRAIGHT_OVER ? 2 : 0;
        break;
    case COME: {                                           /* it stands in the middle for two beats, then it is at the glass in two steps */
        const int how = p->arrival - 1, home_x = p->home_x;
        if (p->beat < 2) {
            if (how == SKIPS) in_middle(c, p, SKIP, SMALL_SKIP, p->beat ? 0 : 4, p->beat);
            else in_middle(c, p, p->beat ? WALK : CALM, p->beat ? SMALL_WALK : SMALL_CALM, 0, 0);
        } else if (p->beat >= 4) {                         /* a hop with its arms up */
            load_pose(c, p, p->beat == 4 ? HAPPY : CALM, 0); show(c, p, GLASS_X, FLOOR_Y - (p->beat == 4 ? 6 : 0), 2, 0);
        } else {
            p->tune = MPET_TUNE_STEP;
            if (how == POPS_UP) { load_pose(c, p, CALM, 0); show(c, p, GLASS_X, GLASS_Y + (p->beat == 2 ? 60 : 28), 2, 0); }      /* from below the picture */
            else {
                if (how != STRAIGHT_OVER) p->home_x = 64 - p->home_w / 2;      /* (it stands in the middle already) */
                on_floor(c, p, WALK, p->beat - 1, 2, p->beat == 2 ? 3 : 0, p->beat == 3);
                p->home_x = home_x;
            }
        }
        if (++p->beat == (how == HANDS_UP ? 6 : 4)) { p->phase = GLASS; p->beat = 0; p->last_touch = ms; }
        break; }
    case GLASS:
        if (p->beat && ms - p->last_touch >= NOBODY) goto leave;
        if (p->given && p->reaction < 0 && ms - p->last_move >= STOPPED && ms - p->calm_since >= STOPPED) goto leave;
        p->beat = 1; step_hearts(p); p->side = !p->side;
        if (p->touched) p->greeted = GREETING;
        if (p->greeted < GREETING) {
            if (p->greeted == 1) p->tune = MPET_TUNE_HAPPY;
            load_pose(c, p, p->greeted & 1 ? HAPPY : CALM, 0); show(c, p, GLASS_X, GLASS_Y, 2, 0);
            p->greeted++;
            break;
        }
        if (p->reaction < 0 && p->stroked_ms >= p->next_happy) {
            p->next_happy += NEXT_HAPPY; p->given++; p->reaction = 0; did |= MPET_HAPPIER; p->points += happier(c, p);
            if (p->given >= MOST_HAPPY) {
                p->finish = another(p, p->finish, FINISHES);
                if (p->finish - 1 == MANY_HEARTS) p->points += happier(c, p);      /* and one more */
                p->tune = MPET_TUNE_WIN; p->phase = JOY; p->beat = 0;
                return next_beat(c, p, ms) | did;
            }
            p->tune = MPET_TUNE_HAPPIER;
        }
        if (p->reaction >= 0 && p->reaction < 3) {         /* up on the beep, down, up */
            const int up = !(p->reaction & 1);
            load_pose(c, p, up ? HAPPY : CALM, 0);
            if (!p->reaction) { p->last_sign = another(p, p->last_sign, 3); pop(p, p->last_sign, GLASS_X, GLASS_Y); }
            show(c, p, GLASS_X, GLASS_Y + (up ? 0 : DUCK), 2, 0);
            p->reaction++;
        } else {
            if (p->reaction >= 0) { p->last_trill = ms - TRILL + BEAT / 2; p->calm_since = ms; }      /* its reaction is just over */
            p->reaction = -1; load_pose(c, p, CALM, 0);
            show(c, p, GLASS_X + (p->stroked ? p->from_x < 64 ? -LEAN : LEAN : 0), GLASS_Y - (!p->stroked && p->side), 2, 0);
        }
        p->stroked = 0;
        break;
    case JOY: {
        const uint8_t *now = FINISH[p->finish - 1][p->beat]; const int y = FLOOR_Y - now[2];
        step_hearts(p); load_pose(c, p, now[0], 0);
        if (now[3]) pop(p, now[3], GLASS_X, y);
        show(c, p, GLASS_X, y, 2, now[1]);
        if (++p->beat == FINISH_BEATS) { p->phase = LEAVE; p->beat = 0; clear_hearts(p); }
        break; }
    leave:
        p->phase = LEAVE; p->beat = 0; clear_hearts(p);
        /* fall through */
    case LEAVE: {                                          /* it turns, is home in two steps and waves */
        if (p->beat == 6) return MPET_OVER;
        if (p->beat < 3) p->tune = MPET_TUNE_STEP;
        if (!p->beat) {
            Rec r; if (in_room(c) && body_of(c, p, &r)) { p->home_x = r.x; p->home_y = r.y; p->home_w = r.w; p->home_h = r.h; }      /* where the game has it by now */
            load_pose(c, p, SIDE, 0); show(c, p, GLASS_X, FLOOR_Y, 2, p->home_x + p->home_w / 2 > 64);
        }
        else if (p->beat == 1) on_floor(c, p, WALK, 1, 2, 3, 0);
        else if (p->beat > 2) {                            /* (no small picture has its arms up: a little hop with its happiest one) */
            const int small_ = p->home_w == SMALL_W, up = p->beat != 4;
            load_pose(c, p, small_ ? up ? SMALL_SKIP : SMALL_CALM : up ? HAPPY : CALM, small_);
            show(c, p, p->home_x, p->home_y - (up && small_ ? 2 : 0), 1, p->home_mirrored);
        }
        else if (p->home_w == SMALL_W) { load_pose(c, p, SMALL_WALK, 1); show(c, p, p->home_x, p->home_y, 1, 1); }
        else on_floor(c, p, WALK, 0, 2, 0, 1);
        p->beat++;
        break; }
    }
    return did;
}

int meets_pet_step(MeetsCore *c, MeetsPet *p, uint32_t ms, int down, int x, int y, int cancel)
{
    if (cancel == 1) { p->tune = 0; return MPET_OVER; }
    if (cancel && p->phase == GLASS) { p->phase = LEAVE; p->beat = 0; clear_hearts(p); }
    if (p->phase == GLASS) {
        if (down) {
            p->last_touch = ms;
            if (abs(x - p->from_x) + abs(y - p->from_y) >= MOVED) { if (p->from_x >= 0) { p->last_move = ms; p->touched = 1; } p->from_x = x; p->from_y = y; }
        }
        if (p->touched && ms - p->last_move < MOVING) {
            p->stroked = 1; p->stroked_ms += ms - p->last_ms;
            if (p->reaction < 0 && ms - p->last_trill >= TRILL) { p->last_trill = ms; p->tune = MPET_TUNE_STROKE; }
        }
    }
    p->last_ms = ms;
    if (ms - p->last_beat < BEAT) return 0;
    learn(c, p);      /* (the game goes on underneath and shows other pictures of it) */
    p->last_beat += BEAT; if (ms - p->last_beat >= BEAT) p->last_beat = ms;
    return next_beat(c, p, ms);
}
#endif  /* TAMA_HAS_MEETS */
