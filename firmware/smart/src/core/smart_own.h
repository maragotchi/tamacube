/* The game's busiest jobs, written for the host from what they do. The Smart's game keeps a tree of picture nodes: every step it moves, scales, turns and
 * fades them, mixes the colour tables and hands the visible ones to the sprite routine. Interpreted, that is more than the ESP32 can do in time; these
 * versions do the same work on the same data in the game's RAM. Whatever is out of the ordinary (a node with a routine of its own, a rare curve) is left to
 * the game's own code: own_do() returns 0 before it has changed anything, or stops between two nodes and leaves the program counter there.
 *
 * SMART_OWN_CHECK (the bench only) runs the game's routine after ours, from the same state, and compares: see own_check().
 * No static data on the board: its internal RAM has none to spare. */
#ifndef SMART_OWN_H
#define SMART_OWN_H

/* ---- numbers: 16.16 fixed point in two words, low word first ---- */
static inline void own_w(uint32_t p, uint16_t v) { p &= 0x3fffffu; if (p < 0x7000u) RAM(p) = v; }
static inline int32_t own_l(uint32_t p) { return (int32_t)hle_l(p); }
static inline void own_wl(uint32_t p, int32_t v) { own_w(p, (uint16_t)v); own_w(p + 1, (uint16_t)((uint32_t)v >> 16)); }
static inline int32_t own_mul(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 16); }
static inline int32_t own_add(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t own_sub(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
#define OWN_ONE 0x10000

static int64_t own_div64(int64_t a, int64_t b)
{
    if (!b) return a < 0 ? INT64_MIN : INT64_MAX;
    const uint64_t q = (a < 0 ? 0 - (uint64_t)a : (uint64_t)a) / (b < 0 ? 0 - (uint64_t)b : (uint64_t)b);
    return (int64_t)((a ^ b) < 0 ? 0 - q : q);
}
/* how far t is between two times: 0 to 1, not limited */
static inline int32_t own_part(int32_t t, int32_t from, int32_t to) { return (int32_t)own_div64((int64_t)own_sub(t, from) * 65536, own_sub(to, from)); }

/* 1024 steps to a full turn; the game's table holds one turn of the sine in 4.12 */
#define OWN_SINES TABLE(0x09262eu)
static inline int32_t own_sin(int32_t angle, unsigned ahead) { return (int32_t)((uint32_t)(int32_t)(int16_t)hle_w(OWN_SINES + ((((uint32_t)angle >> 6) + ahead) & 0x3ffu)) << 4); }

/* the direction of (x, y): 0x1000 to a full turn, by the game's table of tangents */
static int32_t own_direction(int32_t y, int32_t x)
{
    if (!x) return y < 0 ? -0x400 : 0x400;
    const int64_t ax = x < 0 ? -(int64_t)x : x, ay = y < 0 ? -(int64_t)y : y;
    const int64_t slope = (int64_t)(int32_t)ay * 4096 / ((int64_t)(int32_t)ax);
    const int32_t a = slope >= 0x7fffffff ? 0x400 : (int32_t)hle_table_search((int32_t)slope);
    if (x > 0) return y >= 0 ? a : 0x1000 - a;
    return y >= 0 ? 0x800 - a : 0x800 + a;
}

/* ---- a value that changes over time (17 words): 0 its curves (low byte the swing added to it, high byte the way from start to end), 1 the swing's size,
 * 3 and 5 the swing's times, 7 and 9 from and to, 0xb and 0xd their times, 0xf what it is now ---- */
#define OWN_TRACK_NOW 0x0fu
static int own_track_known(uint32_t p)
{
    const uint16_t kinds = hle_w(p);
    return ((kinds & 0xff) == 0 || (kinds & 0xff) == 6 || (kinds & 0xff) >= 13) && ((kinds >> 8) <= 3 || (kinds >> 8) >= 8);
}
static int32_t own_track_way(uint32_t p, int32_t t)
{
    const unsigned kind = hle_w(p) >> 8; const int32_t to = own_l(p + 9);
    if (!kind) return to;
    const int32_t from = own_l(p + 7), start = own_l(p + 0xb), end = own_l(p + 0xd);
    if (from == to || start == end) return to;
    int32_t part = own_part(t, start, end);
    if (part <= 0) return from;
    if (part >= OWN_ONE) return to;
    if (kind >= 8) return 0;
    if (kind == 2) part = OWN_ONE - own_sin((OWN_ONE - part) >> 2, 0);
    else if (kind == 3) part = own_sin(part >> 2, 0);
    return own_add(own_mul(from, OWN_ONE - part), own_mul(to, part));
}
static int32_t own_track_swing(uint32_t p, int32_t t)
{
    if ((hle_w(p) & 0xff) != 6) return 0;
    int32_t part = own_part(t, own_l(p + 3), own_l(p + 5));             /* up, down past the middle, and back: once */
    if (part < 0) return 0;
    if (part > 0x8000) part = 0x8000;
    part = part < 0x4000 ? part * 4 : part < 0xc000 ? 2 * OWN_ONE - part * 4 : part * 4 - 4 * OWN_ONE;
    return own_mul(own_l(p + 1), part);
}
static int32_t own_track(uint32_t p, int32_t t)
{
    const int32_t v = own_add(own_track_way(p, t), own_track_swing(p, t));
    own_wl(p + OWN_TRACK_NOW, v);
    return v;
}

/* ---- a picture's place: x' = [0] x + [2] y + [4], y' = [6] x + [8] y + [0xa] ---- */
typedef struct { int32_t a, b, x, c, d, y; } OwnPlace;
static inline OwnPlace own_place(uint32_t p) { OwnPlace m = { own_l(p), own_l(p + 2), own_l(p + 4), own_l(p + 6), own_l(p + 8), own_l(p + 10) }; return m; }
static inline void own_put_place(uint32_t p, const OwnPlace *m) { own_wl(p, m->a); own_wl(p + 2, m->b); own_wl(p + 4, m->x); own_wl(p + 6, m->c); own_wl(p + 8, m->d); own_wl(p + 10, m->y); }
static void own_move(OwnPlace *m, int32_t x, int32_t y)
{
    m->x = own_add(m->x, own_add(own_mul(m->a, x), own_mul(m->b, y)));
    m->y = own_add(m->y, own_add(own_mul(m->c, x), own_mul(m->d, y)));
}
static void own_scale(OwnPlace *m, int32_t by) { m->a = own_mul(m->a, by); m->b = own_mul(m->b, by); m->c = own_mul(m->c, by); m->d = own_mul(m->d, by); }
static void own_turn(OwnPlace *m, int32_t angle)
{
    const int32_t s = own_sin(angle, 0), k = own_sin(angle, 0x100), minus = own_sub(0, s);
    const int32_t a = own_add(own_mul(m->a, k), own_mul(m->b, s)), b = own_add(own_mul(m->a, minus), own_mul(m->b, k));
    const int32_t c = own_add(own_mul(m->c, k), own_mul(m->d, s)), d = own_add(own_mul(m->c, minus), own_mul(m->d, k));
    m->a = a; m->b = b; m->c = c; m->d = d;
}

/* ---- a node of the picture tree ---- */
enum { N_FLAGS = 0x02, N_EVENTS = 0x03, N_LOOK = 0x04, N_COLOURS = 0x05, N_ALPHA = 0x06, N_CEL = 0x09, N_X = 0x0a, N_Y = 0x1b, N_ANGLE = 0x2c, N_SCALE = 0x3d, N_FADE = 0x4e, N_TINT = 0x5f,
       N_DEPTH = 0x70, N_AT_X = 0x72, N_AT_Y = 0x74, N_FADED = 0x76, N_TINTED = 0x78, N_TIME = 0x7a, N_PLACE = 0x7c, N_PARENT = 0x88, N_CHILD = 0x8a, N_NEXT = 0x8c, N_ROUTINE = 0x90,
       N_MOTION = 0x94, N_FOLLOWER = 0x96, N_TEXT = 0x98, N_SIZE = 0x9a };
static inline int own_track_over(uint32_t n, unsigned k, int32_t t) { return own_l(n + N_X + 0x11 * k + 0x0d) <= t; }
/* one that can be moved here: no curve we do not have, and nothing that is removed as one of its six values gets to its end (bits 8 to 13 of its events) */
static int own_node_known(uint32_t n, int32_t t)
{
    const uint16_t events = hle_w(n + N_EVENTS);
    if (hle_w(n + N_FLAGS) & 2) return 1;                               /* hidden: nothing is done but its children */
    for (unsigned k = 0; k < 6; k++) if (!own_track_known(n + N_X + 0x11 * k) || ((events >> (8 + k) & 1) && own_track_over(n, k, t))) return 0;
    return 1;
}
/* and has no routine of its own */
static int own_node_plain(uint32_t n, int32_t t) { return ((hle_w(n + N_FLAGS) & 2) || !hle_l(n + N_ROUTINE)) && own_node_known(n, t); }
#define OWN_NODE_CYCLES 7500u                                           /* each half */
#define OWN_HIDDEN_CYCLES 1100u
/* a text's clock: the next letter when its wait is over */
static void own_text_step(uint32_t q)
{
    const uint16_t flags = hle_w(q + 7);
    if (!(flags & 1) || (flags & 0x0c) || (int16_t)hle_w(q + 0x14) <= 0) return;
    const int16_t left = (int16_t)(hle_w(q + 0x15) - 1);
    if (left > 0) { own_w(q + 0x15, (uint16_t)left); return; }
    own_w(q + 0x16, (uint16_t)(hle_w(q + 0x16) + 1)); own_w(q + 0x15, hle_w(q + 0x14));
}
#ifdef SMART_OWN_CHECK
static int own_moved, own_hidden, own_seen, own_turned;
#define OWN_ONE_MORE(x) ((x)++)
#define OWN_RESET() (own_moved = own_hidden = own_seen = own_turned = 0)
#else
#define OWN_ONE_MORE(x) ((void)0)
#define OWN_RESET() ((void)0)
#endif
/* the first half: from where its parent is, and its six values now. Bits 0 to 5 of its events: which of them, once over, are to be told (bit 14) */
static void own_node_begin(UnspCore *c, uint32_t n, int32_t t)
{
    const uint32_t parent = hle_l(n + N_PARENT); const uint16_t flags = hle_w(n + N_FLAGS), events = hle_w(n + N_EVENTS);
    OwnPlace m = { OWN_ONE, 0, 0, 0, OWN_ONE, 0 };
    if (parent && (flags & 0x200)) m = own_place(parent + N_PLACE);
    own_put_place(n + N_PLACE, &m); own_wl(n + N_TIME, t);
    if (flags & 2) { c->cycles += OWN_HIDDEN_CYCLES; OWN_ONE_MORE(own_hidden); return; }
    c->cycles += OWN_NODE_CYCLES; OWN_ONE_MORE(own_moved);
    for (unsigned k = 0; k < 6; k++) own_track(n + N_X + 0x11 * k, t);
    for (unsigned k = 0; k < 6; k++) if ((events >> k & 1) && own_track_over(n, k, t)) { own_w(n + N_EVENTS, events | 0x4000); break; }
}
/* the second: where that puts it, how faded it is, and what hangs on it */
static void own_mark(uint32_t mark, const OwnPlace *m);
static void own_node_end(uint32_t n)
{
    const uint32_t parent = hle_l(n + N_PARENT); const uint16_t flags = hle_w(n + N_FLAGS);
    const int32_t fade = own_l(n + N_FADE + OWN_TRACK_NOW), tint = own_l(n + N_TINT + OWN_TRACK_NOW);
    OwnPlace m = own_place(n + N_PLACE);
    own_move(&m, own_l(n + N_X + OWN_TRACK_NOW), own_l(n + N_Y + OWN_TRACK_NOW));
    if (!(flags & 0x400)) own_scale(&m, own_l(n + N_SCALE + OWN_TRACK_NOW));
    if (!(flags & 0x800)) own_turn(&m, own_l(n + N_ANGLE + OWN_TRACK_NOW));
    own_put_place(n + N_PLACE, &m);
    own_wl(n + N_AT_X, m.x); own_wl(n + N_AT_Y, m.y);
    own_wl(n + N_FADED, parent && (flags & 0x80) ? own_mul(fade, own_l(parent + N_FADED)) : fade);
    own_wl(n + N_TINTED, parent && (flags & 0x100) ? own_sub(OWN_ONE, own_mul(own_sub(OWN_ONE, tint), own_sub(OWN_ONE, own_l(parent + N_TINTED)))) : tint);
    const uint32_t text = hle_l(n + N_TEXT), motion = hle_l(n + N_MOTION), follower = hle_l(n + N_FOLLOWER);
    if (text) own_text_step(text);
    if (motion && !(hle_w(motion + 2) & 1)) {                           /* its motion is over: forget it, and tell if asked to */
        if (hle_w(n + N_EVENTS) & 0x40) own_w(n + N_EVENTS, hle_w(n + N_EVENTS) | 0x4000);
        own_wl(n + N_MOTION, 0);
    }
    if (follower && !hle_w(follower + 5)) {
        if (hle_w(n + N_EVENTS) & 0x80) own_w(n + N_EVENTS, hle_w(n + N_EVENTS) | 0x4000);
        own_wl(n + N_FOLLOWER, 0);
    } else if (follower) {                                              /* something that goes where a point of the node goes */
        own_mark(follower, &m);
    }
}
static void own_node_step(UnspCore *c, uint32_t n, int32_t t) { own_node_begin(c, n, t); if (!(hle_w(n + N_FLAGS) & 2)) { own_node_end(n); c->cycles += OWN_NODE_CYCLES; } }
/* is all of it plain: the node, its brothers and everything below? */
static int own_tree_plain(uint32_t n, int32_t t, int depth)
{
    for (int left = 200; n; n = hle_l(n + N_NEXT)) {
        if (!--left || !own_node_plain(n, t)) return 0;
        const uint32_t child = hle_l(n + N_CHILD);
        if (child && (depth > 6 || !own_tree_plain(child, t, depth + 1))) return 0;
    }
    return 1;
}
static void own_tree_step(UnspCore *c, uint32_t n, int32_t t)
{
    for (; n; n = hle_l(n + N_NEXT)) { own_node_step(c, n, t); const uint32_t child = hle_l(n + N_CHILD); if (child) own_tree_step(c, child, t); }
}

/* ---- a node as a sprite (15 words, the same the sprite routine reads) ---- */
static int32_t own_zoom_step(int32_t scale)              /* which of the 64 sizes the picture chip has: 0x20 is the real one, twice as big 0x24 */
{
    if (scale > 0xfd6f && scale <= 0x1028f) return 0x20;
    int32_t z = scale >= OWN_ONE ? (int16_t)(((uint32_t)scale * 4u + 0x8000u) >> 16) + 0x1c : (int16_t)(((uint32_t)scale * 32u + 0x8000u) >> 16);
    return z < 0 ? 0 : z > 0x3f ? 0x3f : z;
}
static inline void own_field(uint32_t p, uint16_t mask, uint32_t bits) { own_w(p, (uint16_t)((hle_w(p) & ~mask) | (bits & mask))); }
/* the game's pictures are in sets: set 0, always there, and up to seven that a screen has loaded. A cel with the top bit set names one of those: its number is
 * looked up in the list at 0x0611. -1: not loaded (the game's own code deals with that) */
static int own_set_of(uint16_t cel)
{
    if (!(cel & 0x8000) || cel == 0xffff) return 0;
    for (unsigned i = 0; i < 7; i++) { const uint16_t w = RAM(0x0611 + i); if ((w & 0x8000) && (w & 0xff) == (cel >> 8 & 0x7f)) return w >> 8 & 0x7f; }
    return -1;
}
/* the cel's part of a sprite, from the tables of its set (at 0x0d15, 8 words each: where its palettes, tiles, frames and cels are) */
static void own_cel(uint32_t s, uint16_t cel)
{
    const int none = cel == 0xffff; const uint32_t set = 0x0d15u + 8u * (uint32_t)own_set_of(cel);
    if (none) cel = 0;
    own_w(s + 8, cel);
    if (cel & 0x8000) cel &= 0xff;
    const uint32_t record = 3u * cel + hle_l(set + 6); const uint16_t frames = hle_w(record), colours = hle_w(record + 2);
    own_wl(s, (int32_t)record); own_wl(s + 2, (int32_t)(4u * frames + hle_l(set + 4)));
    own_wl(s + 4, (int32_t)((uint16_t)(colours << 2) + hle_l(set + 2))); own_wl(s + 6, (int32_t)hle_l(set));
    own_field(s + 0x0d, 0x1000, none ? 0x1000 : 0);
}
enum { DRAW_DONE, DRAW_ZOOMED, DRAW_PIECES, DRAW_NOT };
/* fade and tint: what the rest of the game's routine uses. The sprite is made at s, in the stack frame the game has for it. */
static int own_draw(uint32_t n, uint32_t s, int32_t *fade_out, int32_t *tint_out)
{
    const uint16_t flags = hle_w(n + N_FLAGS), look = hle_w(n + N_LOOK), cel = hle_w(n + N_CEL);
    const int pieces = look >> 14 & 1;                                  /* a cel made of pieces: the game draws them one by one */
    if (!pieces && own_set_of(cel) < 0) return DRAW_NOT;
    int32_t fade = (int32_t)(uint32_t)((uint64_t)hle_l(n + N_FADED) * hle_w(n + N_ALPHA)) >> 16, tint = own_l(n + N_TINTED) >> 11;
    fade = fade < 0 ? 0 : fade > 0x40 ? 0x40 : fade; tint = tint < 0 ? 0 : tint > 0x20 ? 0x20 : tint;
    *fade_out = fade; *tint_out = tint;
    if (flags & 0x8000) return DRAW_DONE;
    const int32_t a = own_l(n + N_PLACE), b = own_l(n + N_PLACE + 2), c = own_l(n + N_PLACE + 6);
    const int32_t scale = flags & 0x400 ? OWN_ONE : (int32_t)hle_sqrt(own_add(own_mul(a, a), own_mul(b, b)));
    OWN_ONE_MORE(own_seen); if (!(flags & 0x800) && c) OWN_ONE_MORE(own_turned);
    const int32_t angle = flags & 0x800 ? 0 : own_direction(c, a) << 4;
    const uint16_t colours = hle_w(n + N_COLOURS);
    own_cel(s, pieces ? 0 : cel);
    own_w(s + 9, hle_w(n + N_AT_X + 1)); own_w(s + 0x0a, hle_w(n + N_AT_Y + 1));
    own_field(s + 0x0b, 0xffff, (uint32_t)(look >> 7) << 14 | (uint32_t)(hle_w(n + 1) >> 14) << 12 | (uint32_t)own_zoom_step(scale) << 6 | ((uint32_t)(angle >> 10) & 0x3f));
    own_w(s + 0x0c, (uint16_t)((colours & 0xff) | (colours >> 9) << 8));
    own_field(s + 0x0d, 0x0fff, (uint32_t)(fade & 0x7f) << 2 | (look >> 1 & 1) << 11 | (look >> 2 & 1) << 10 | (look >> 13 & 1) << 9 | (look >> 11 & 1) | (look >> 12 & 1) << 1);
    own_w(s + 0x0e, (uint16_t)((look >> 9 & 3) | (flags & 0x1000 ? 0u : (uint32_t)(tint & 0x3f) << 2) | ((look >> 9 & 3) == 3 ? (uint32_t)hle_w(n + N_DEPTH) << 8 : 0u)));
    const unsigned size = hle_w(s + 0x0b) >> 6 & 0x3f;
    if ((!fade && !(look & 1)) || !size || cel == 0xffff) return DRAW_DONE;
    if (pieces) return DRAW_PIECES;
    if (size != 0x20 || (hle_w(s + 0x0b) & 0x3f)) return DRAW_ZOOMED;
    hle_sprite(s);
    return DRAW_DONE;
}

/* ---- the colour tables: four sets of 16 slots (4 words each) and their 256 colours. A slot copies its colours from where they are, mixed as it says, then
 * the two fades of the whole screen go over it. ---- */
static inline uint16_t own_mix1(uint16_t c, uint16_t to, uint16_t by) { return (uint16_t)(c + ((uint16_t)(by * (uint16_t)(to - c)) >> 5)); }
static inline uint16_t own_mix(uint16_t w, uint16_t r, uint16_t g, uint16_t b, uint16_t by)        /* by 32nds towards another colour; the top bit (see-through) stays */
{
    return (uint16_t)((w & 0x8000) | (uint16_t)(own_mix1(w >> 10 & 31, r, by) << 10) | (uint16_t)(own_mix1(w >> 5 & 31, g, by) << 5) | own_mix1(w & 31, b, by));
}
static inline uint16_t own_dark1(uint16_t c, uint16_t by) { return (uint16_t)(c - ((uint16_t)(by * c) >> 5)); }
static inline uint16_t own_dark(uint16_t w, uint16_t by)
{
    return (uint16_t)((w & 0x8000) | (uint16_t)(own_dark1(w >> 10 & 31, by) << 10) | (uint16_t)(own_dark1(w >> 5 & 31, by) << 5) | own_dark1(w & 31, by));
}
static void own_fade(uint32_t at, unsigned n, uint16_t how, uint16_t colour)          /* how: bits 2 and 3 to black, to white or to a colour, from bit 10 on how far */
{
    const unsigned kind = how >> 2 & 3; const uint16_t by = how >> 10;
    if (!by || !kind) return;
    for (; n; n--, at++) {
        const uint16_t w = hle_w(at);
        own_w(at, kind == 1 ? own_dark(w, by) : kind == 2 ? own_mix(w, 31, 31, 31, by) : own_mix(w, colour >> 10 & 31, colour >> 5 & 31, colour & 31, by));
    }
}
static void own_colours(unsigned set)
{
    for (; set < 4; set++) {
        const uint32_t base = 0x61fu + 0x141u * set;
        for (unsigned slot = 0; slot < 16; slot++) {
            const uint32_t rec = base + 1 + 4 * slot, to = base + 0x41 + 16 * slot; uint32_t from = hle_l(rec + 2);
            if (!from) continue;
            const uint16_t how = hle_w(rec), which = hle_w(rec + 1); const unsigned size = ((how >> 11) + 1) << 1 & 15, n = (uint16_t)(1u << size), kind = how >> 3 & 3; const uint16_t by = how >> 5 & 0x3f;
            uint32_t other = from + (uint32_t)(int32_t)(int16_t)((which >> 8) << size);
            from += (uint32_t)(int32_t)(int16_t)((which & 0xff) << size);
            if (!kind || !by) for (unsigned i = 0; i < n; i++) own_w(to + i, hle_w(from + i));
            else for (unsigned i = 0; i < n; i++) {
                const uint16_t w = hle_w(from + i);
                if (kind == 1) own_w(to + i, own_dark(w, by));
                else { const uint16_t v = kind == 2 ? 0x7fff : hle_w(other + i); own_w(to + i, own_mix(w, v >> 10 & 31, v >> 5 & 31, v & 31, by)); }
            }
            if (how & 4) own_fade(to, n, RAM(0x0b2a), RAM(0x0b2c));
            if (how & 2) own_fade(to, n, RAM(0x0b27), RAM(0x0b29));
        }
    }
}

/* ---- an item of a menu's layer (0xaa words): a place, six changing values and an offset like a node's, but it hangs on another item, not in a tree ---- */
enum { I_FLAGS = 0x02, I_FOLLOWS = 0x03, I_LEFT = 0x08, I_TOP = 0x09, I_MORE_X = 0x0a, I_MORE_Y = 0x0b, I_X = 0x1e, I_Y = 0x2f, I_SCALE = 0x40, I_ANGLE = 0x51, I_FADE = 0x62, I_TINT = 0x73,
       I_AT_X = 0x84, I_AT_Y = 0x86, I_FADED = 0x88, I_TINTED = 0x8a, I_PLACE = 0x8c, I_LAYER = 0x9c, I_ON = 0x9e, I_SWAY = 0xa8, I_SIZE = 0xaa };
enum { L_COUNT = 0x29, L_SHOWN = 0x2a, L_ITEMS = 0x2b, L_ROW = 0x2d, L_MARKS = 0x2f, M_COUNT = 0x04, M_LIST = 0x0a, M_SIZE = 0x22 };   /* a layer; the marks that go where its items go */
static int own_item_known(uint32_t o) { for (unsigned k = 0; k < 6; k++) if (!own_track_known(o + I_X + 0x11 * k)) return 0; return 1; }
static void own_show(uint32_t layer, uint32_t what)                     /* to the end of the layer's row of things to draw */
{
    const uint16_t k = hle_w(layer + L_SHOWN);
    own_w(layer + L_SHOWN, (uint16_t)(k + 1)); own_wl(hle_l(layer + L_ROW) + (uint32_t)((int32_t)(int16_t)k * 2), (int32_t)what);
}
static void own_mark(uint32_t mark, const OwnPlace *m)                  /* where a point of the place m is now */
{
    const int32_t x = (int32_t)((uint32_t)hle_w(mark + 0x0e) << 16), y = (int32_t)((uint32_t)hle_w(mark + 0x0f) << 16);
    own_w(mark + 0x0c, (uint16_t)(own_add(m->x, own_add(own_mul(m->a, x), own_mul(m->b, y))) >> 16));
    own_w(mark + 0x0d, (uint16_t)(own_add(m->y, own_add(own_mul(m->c, x), own_mul(m->d, y))) >> 16));
}
static void own_item_step(UnspCore *c, uint32_t o, int32_t t)
{
    const uint32_t on = hle_l(o + I_ON), layer = hle_l(o + I_LAYER), sway = hle_l(o + I_SWAY); const uint16_t flags = hle_w(o + I_FLAGS), follows = hle_w(o + I_FOLLOWS);
    OwnPlace m = { OWN_ONE, 0, 0, 0, OWN_ONE, 0 };
    if (on && (follows & 4)) m = own_place(on + I_PLACE);
    c->cycles += 2100;
    if (!(flags & 1)) { own_put_place(o + I_PLACE, &m); return; }
    int32_t x = own_track(o + I_X, t), y = own_track(o + I_Y, t), scale = own_track(o + I_SCALE, t), angle = own_track(o + I_ANGLE, t);
    const int32_t fade = own_track(o + I_FADE, t), tint = own_track(o + I_TINT, t);
    x = own_add(x, (int32_t)((uint32_t)(uint16_t)(hle_w(o + I_LEFT) + hle_w(o + I_MORE_X)) << 16)); y = own_add(y, (int32_t)((uint32_t)(uint16_t)(hle_w(o + I_TOP) + hle_w(o + I_MORE_Y)) << 16));
    if (sway) {
        x = own_add(x, own_l(sway + 0x19)); y = own_add(y, own_l(sway + 0x2a));
        scale = own_mul(own_l(sway + 0x4c), scale); angle = own_add(own_l(sway + 0x3b), angle);
    }
    own_move(&m, x, y); own_scale(&m, scale); own_turn(&m, angle);
    own_put_place(o + I_PLACE, &m); own_wl(o + I_AT_X, m.x); own_wl(o + I_AT_Y, m.y);
    own_wl(o + I_FADED, on && (follows & 1) ? own_mul(fade, own_l(on + I_FADED)) : fade);
    own_wl(o + I_TINTED, on && (follows & 2) ? own_sub(OWN_ONE, own_mul(own_sub(OWN_ONE, tint), own_sub(OWN_ONE, own_l(on + I_TINTED)))) : tint);
    if (!(flags & 0x2000)) own_show(layer, o);
    const uint32_t marks = hle_l(layer + L_MARKS); const int32_t n = own_l(marks + M_COUNT);
    for (int32_t i = 0; i < n; i++) { const uint32_t k = hle_l(marks + M_LIST) + (uint32_t)i * M_SIZE; c->cycles += 370; if (hle_l(k + 0x1e) == o && (hle_w(k + 3) & 0x200)) own_mark(k, &m); }
    c->cycles += 12500;
}
/* the next item from i on that something has to be done with */
enum { ITEMS_FREE, ITEMS_TOLD, ITEMS_AGAIN };
static int32_t own_item_next(uint32_t layer, int32_t i, int which)
{
    const int32_t n = (int16_t)hle_w(layer + L_COUNT); const uint32_t items = hle_l(layer + L_ITEMS);
    for (; i < n; i++) {
        const uint32_t o = items + (uint32_t)i * I_SIZE; const uint16_t flags = hle_w(o + I_FLAGS);
        if (!(flags & 1)) continue;
        if (which == ITEMS_TOLD ? flags >> 13 & 1 : !hle_l(o + I_ON) && (which == ITEMS_FREE || (flags & 2))) break;
    }
    return i;
}

/* ---- text: letters are the cels of a sprite. 0 ends it, 0xf000 a line, 0xf001 a page; the others from there to 0xf015 are commands ---- */
static inline int own_letter(uint16_t w) { return w && (w < 0xf000 || w > 0xf015); }
static int own_text_left(uint32_t q, uint32_t p, uint16_t *left)        /* where a line starts: at 0, half its width or all of it before that */
{
    const unsigned align = hle_w(q + 7) >> 5 & 3; int16_t n = 0;
    for (;; p++) { const uint16_t w = hle_w(p); if (!w || w == 0xf000 || w == 0xf001) break; if (own_letter(w)) n++; }
    const int16_t wide = (int16_t)((int16_t)(hle_w(q + 0x0c) + hle_w(q + 0x0e)) * (1 - n));
    *left = !n || align == 0 || align == 3 ? 0 : align == 2 ? (uint16_t)wide : (uint16_t)((wide < 0 ? wide + 1 : wide) >> 1);
    return n;
}
/* a cel made of pieces: one piece, unpacked to 11 words. Its first word says which of the last eight are there */
static void own_piece(uint32_t set, uint32_t frame, uint16_t k, uint32_t out)       /* the set's other tables: at 0x0df6, 0x28 words each */
{
    const uint32_t at = hle_l(set + 0x20) + (uint32_t)(int32_t)(int16_t)(uint16_t)((uint16_t)(hle_w(frame) + k) << 1); uint32_t p = hle_l(set + 0x1e) + hle_l(at);
    const uint16_t has = hle_w(p++);
    own_w(out + 1, hle_w(p++)); own_w(out + 2, hle_w(p++));
    own_w(out + 6, has & 0x04 ? hle_w(p++) : 0); own_w(out + 7, has & 0x08 ? hle_w(p++) : 0); own_w(out + 4, has & 0x10 ? hle_w(p++) : 0);
    own_w(out + 3, has & 0x20 ? hle_w(p++) : 0x1000); own_w(out + 5, has & 0x40 ? hle_w(p++) : 0x40);
    own_w(out + 8, has & 0x80 ? hle_w(p++) : 0); own_w(out + 9, has & 0x100 ? hle_w(p++) : 0); own_w(out + 10, has & 0x200 ? hle_w(p++) : 0); own_w(out, has & 0x400 ? hle_w(p++) : 0);
}

/* A picture that belongs to a screen: its name (the set in the high byte) finds a packed record in the set's tables at 0x0df6. The first word's top four bits
 * are the record's kind and the others say which of its values are there; o gets them one by one. -1: a kind or a name that is left to the game */
static uint32_t own_record_tables(uint16_t *name)
{
    const int set = *name == 0xffff ? -1 : own_set_of(*name);
    if (*name & 0x8000) *name &= 0xff;
    return set < 0 ? 0 : 0x0df6u + 0x28u * (uint32_t)set;
}
static int own_record(uint32_t tables, uint16_t name, uint16_t *o)
{
    uint32_t p = hle_l(tables + 0x0a) + hle_w(hle_l(tables + 8) + name); const uint16_t has = hle_w(p++); const int kind = has >> 12;
    if (kind > 2) return -1;
    o[1] = hle_w(p++); o[2] = hle_w(p++);
#define OWN_VALUE(k, bit, otherwise) o[k] = has & (bit) ? hle_w(p++) : (otherwise)
    if (kind) { OWN_VALUE(3, 0x01, 0); OWN_VALUE(4, 0x08, 0); }
    if (kind == 1) { OWN_VALUE(5, 0x10, 0x1000); OWN_VALUE(6, 0x20, 0x40); OWN_VALUE(7, 0x40, 0); OWN_VALUE(8, 0x80, 0); OWN_VALUE(9, 0x100, 0); OWN_VALUE(10, 0x400, 0); }
    if (kind == 2) { OWN_VALUE(5, 0x10, 0); OWN_VALUE(6, 0x40, 0x40); OWN_VALUE(7, 0x80, 0); OWN_VALUE(8, 0x100, 0); OWN_VALUE(9, 0x400, 0); }
    OWN_VALUE(0, 0x800, 0);
#undef OWN_VALUE
    return kind;
}
static const uint8_t own_record_words[] = { 3, 11, 10 };

/* ---- sorting pointers by the number they point to, equal ones as they were ---- */
static void own_sort(uint32_t list, int32_t n)
{
    for (int32_t i = 1; i < n; i++) {
        const uint32_t p = hle_l(list + 2u * (uint32_t)i), key = hle_l(p); int32_t k = i;
        while (k > 0) { const uint32_t q = hle_l(list + 2u * (uint32_t)(k - 1)); if (hle_l(q) <= key) break; own_wl(list + 2u * (uint32_t)k, (int32_t)q); k--; }
        if (k != i) own_wl(list + 2u * (uint32_t)k, (int32_t)p);
    }
}

/* ---- the calendar: a day counted from the start of a year, as the year, month (4 bits) and day (6 bits) ---- */
static int own_leap(uint16_t y) { return (!(y & 3) && y % 100) || y % 400 == 0; }
static void own_date(uint16_t year, uint32_t days, uint32_t out)
{
    for (;;) { const uint32_t n = own_leap(year) ? 366 : 365; if (n > days) break; days -= n; year++; }
    unsigned month = 1;
    for (;;) { const uint32_t n = hle_w(TABLE(0x095ee9u) + month) + (month == 2 && own_leap(year)); if (n > days) break; days -= n; if (++month > 12) break; }
    own_w(out, (uint16_t)((year & 0x0fff) | month << 12)); own_field(out + 1, 0x3f, days + 1);
}

/* ---- the hooks: the game is about to run the routine (or the loop) at lpc ---- */
static inline uint32_t own_arg(uint32_t sp, unsigned k) { return (uint32_t)RAM((sp + k) & 0xffff) | (uint32_t)RAM((sp + k + 1) & 0xffff) << 16; }      /* the first one is at 3 */
static int own_ret(UnspCore *c, int n, uint64_t v) { for (int i = 0; i < n; i++, v >>= 16) c->r[1 + i] = (uint16_t)v; unsp_host_retf(c); return 1; }
static inline int own_goto(UnspCore *c, uint32_t pc) { c->r[U_PC] = (pc + moved) & 0xffff; return 1; }
#ifdef SMART_OWN_CHECK
static uint32_t own_skip_to, own_key; static int own_nret;                       /* what the check leaves out: the stack below this address; how many registers it compares */
#define OWN_CHECKED(below, nret) (own_skip_to = (below) & 0xffff, own_nret = (nret))
static double own_n[4];                                                     /* what the time a routine takes may depend on, for own_costs */
#define OWN_COUNTS(a, b, d) (own_n[1] = (a), own_n[2] = (b), own_n[3] = (d))
#define OWN_AS_FAR(at) (own_key = (at) & 0xffff)                       /* a loop left half way: the game's has come as far when it has the same count there */
#else
#define OWN_CHECKED(below, nret) ((void)0)
#define OWN_AS_FAR(at) ((void)0)
#define OWN_COUNTS(a, b, d) ((void)0)
#endif
#define OWN_DIVIDE_CYCLES 10000u
#define OWN_HOOKS 0x091f1d, 0x03fd4c, 0x01ffed, 0x00ffa6, 0x090f29, 0x0920ff, 0x092536, 0x078063, 0x078097, 0x0783c1, 0x091535, 0x05986b, 0x059a65, 0x059b89, 0x059d77, 0x0568f6, 0x04593f, 0x060243, \
                  0x06a9b1, 0x015763, 0x015c7c, 0x015fcd, 0x0173a0, 0x0174a1, 0x01a4de, 0x0162d8, 0x07aa58, \
                  0x0911bf, 0x091287, 0x059486, 0x0594be, 0x04500d, 0x00f0bf, 0x05b585, 0x05b612, 0x05b754, 0x01b5bf, 0x01a0a3, 0x01a107, 0x01a16a, 0x01a1fd, 0x009095, \
                  0x077ff4, 0x00ed23, 0x00ed7c, 0x00edd5, 0x00e4cc, 0x03e1a6
static int own_do(UnspCore *c, uint32_t lpc)
{
    const uint32_t sp = c->r[U_SP] & 0xffff, bp = c->r[U_BP] & 0xffff;
    switch (lpc) {
    case 0x01ffed: OWN_CHECKED(sp + 7, 2); c->cycles += 110; return own_ret(c, 2, own_arg(sp, 3) * own_arg(sp, 5));
    case 0x00ffa6: { const uint32_t v = own_arg(0x060e - 3, 3) * 0x41c64e6du + 0x3039u; OWN_CHECKED(sp + 3, 2); own_wl(0x060e, (int32_t)v); c->cycles += 206; return own_ret(c, 2, v); }     /* the C library's random numbers */
    case 0x090f29: OWN_CHECKED(sp + 11, 4); c->cycles += 3000; return own_ret(c, 4, (uint64_t)own_div64((int64_t)arg64(sp, 3), (int64_t)arg64(sp, 7)));
    case 0x091f1d: {                                                    /* the division of two 64-bit fractions, 56 bits of it; the last bit says that something was left over */
        uint64_t a = (uint64_t)own_arg(sp, 3) | (uint64_t)own_arg(sp, 5) << 32, q = 0; const uint64_t b = (uint64_t)own_arg(sp, 7) | (uint64_t)own_arg(sp, 9) << 32; unsigned bit = 1, left;
        OWN_CHECKED(sp + 3, 4);
        for (int i = 0; i < 56; i++) { a = bit ? a - b : a + b; bit = !(a >> 63); a <<= 1; q = q << 1 | bit; }
        for (unsigned i = 0; i < 4; i++) RAM((sp + 3 + i) & 0xffff) = (uint16_t)(a >> 16 * i);
        left = (unsigned)(q >> 16) & 0xffff;                            /* the game's own slip: it looks at a part of the answer here instead of at the rest */
        if (a >> 63) { a += b; a += b; left = (unsigned)(a >> 32) & 0xffff; }
        c->cycles += OWN_DIVIDE_CYCLES;
        return own_ret(c, 4, q | ((a >> 48) || left ? 1u : 0u));
    }
    case 0x03fd4c: {                                                    /* waking up: the button has to be up for 100 passes of a millisecond each. While it is down they only count from 0 again */
        if (!(live_mask & 16)) return 0;
        const uint64_t next = next_event_cycles(), pass = (uint64_t)(cpu_hz / 1000);
        RAM((c->r[U_BP] + 3) & 0xffff) = 0; c->cycles += next > c->cycles + pass || next <= c->cycles ? pass : next - c->cycles; c->stop = 1; return 1;
    }
    case 0x0920ff: { const uint16_t a = RAM((sp + 3) & 0xffff), b = RAM((sp + 4) & 0xffff); OWN_CHECKED(sp + 5, 1); c->cycles += 260; return own_ret(c, 1, b ? a % b : 0xffff); }
    case 0x092536: {                                                    /* the entry of a list (9 words each) with this number; the second one if there is none */
        const uint16_t id = RAM((sp + 3) & 0xffff); uint32_t p = TABLE(0x093230u); OWN_CHECKED(sp + 4, 2);
        while (hle_w(p) != 0xfff0) { if (hle_w(p) == id) return own_ret(c, 2, p); p += 9; c->cycles += 90; }
        return own_ret(c, 2, TABLE(0x093239u));
    }
    case 0x078063: OWN_CHECKED(sp + 5, 2); c->cycles += 120; return own_ret(c, 2, (uint32_t)own_sin((int32_t)own_arg(sp, 3), 0));
    case 0x078097: OWN_CHECKED(sp + 5, 2); c->cycles += 120; return own_ret(c, 2, (uint32_t)own_sin((int32_t)own_arg(sp, 3), 0x100));
    case 0x0783c1: OWN_CHECKED(sp + 7, 2); OWN_COUNTS(own_arg(sp, 5) != 0, own_arg(sp, 3) != 0, 0); c->cycles += 1130; return own_ret(c, 2, (uint32_t)own_direction((int32_t)own_arg(sp, 3), (int32_t)own_arg(sp, 5)));
    case 0x091535: { const int32_t n = (int32_t)own_arg(sp, 5); if (n > 400) return 0; OWN_CHECKED(sp + 7, 0); OWN_COUNTS(n, 0, 0); own_sort(own_arg(sp, 3), n); c->cycles += 100u + 320u * (uint32_t)(n > 0 ? n : 0); return own_ret(c, 0, 0); }
    case 0x05986b: {                                                    /* a point through a place */
        const OwnPlace m = own_place(own_arg(sp, 5)); const uint32_t in = own_arg(sp, 7), out = own_arg(sp, 3); const int32_t x = own_l(in), y = own_l(in + 2); OWN_CHECKED(sp + 9, 0);
        own_wl(out, own_add(m.x, own_add(own_mul(m.a, x), own_mul(m.b, y)))); own_wl(out + 2, own_add(m.y, own_add(own_mul(m.c, x), own_mul(m.d, y)))); c->cycles += 1100; return own_ret(c, 0, 0);
    }
    case 0x059a65: { const uint32_t p = own_arg(sp, 3); OwnPlace m = own_place(p); OWN_CHECKED(sp + 9, 0); own_move(&m, (int32_t)own_arg(sp, 5), (int32_t)own_arg(sp, 7)); own_put_place(p, &m); c->cycles += 1050; return own_ret(c, 0, 0); }
    case 0x059b89: { const uint32_t p = own_arg(sp, 3); OwnPlace m = own_place(p); OWN_CHECKED(sp + 7, 0); own_scale(&m, (int32_t)own_arg(sp, 5)); own_put_place(p, &m); c->cycles += 950; return own_ret(c, 0, 0); }
    case 0x059d77: { const uint32_t p = own_arg(sp, 3); OwnPlace m = own_place(p); OWN_CHECKED(sp + 7, 0); own_turn(&m, (int32_t)own_arg(sp, 5)); own_put_place(p, &m); c->cycles += 2200; return own_ret(c, 0, 0); }
    case 0x0568f6: { const uint32_t p = own_arg(sp, 3); if (!own_track_known(p)) return 0; OWN_CHECKED(sp + 7, 0); own_track(p, (int32_t)own_arg(sp, 5)); c->cycles += 1080; return own_ret(c, 0, 0); }
    case 0x04593f: OWN_CHECKED(sp + 5, 1); c->cycles += 200; return own_ret(c, 1, (uint32_t)own_zoom_step((int32_t)own_arg(sp, 3)));
    case 0x060243: {                                                    /* the colour tables, from the set in [bp] on */
        const unsigned set = RAM(bp); if (set > 3) return 0;
        OWN_CHECKED(bp + 0x43, 0); own_colours(set); RAM(bp) = 4; c->cycles += 24300; return own_goto(c, 0x0606f2);
    }
    case 0x06a9b1: OWN_CHECKED(sp + 8, 0); if (own_arg(sp, 4) > 100000) return 0; own_date(RAM((sp + 3) & 0xffff), own_arg(sp, 4), own_arg(sp, 6)); c->cycles += 11000; return own_ret(c, 0, 0);
    case 0x015763: {                                                    /* the next node of a row of brothers: [bp + 0x63] is the node, [bp + 0x65] the time */
        const uint32_t at = bp + 0x63; uint32_t n = own_arg(at, 0); const int32_t t = (int32_t)own_arg(at, 2); int done = 0;
        OWN_CHECKED(bp + 0x67, 0); OWN_AS_FAR(at);
        while (n && own_node_plain(n, t)) {
            const uint32_t child = hle_l(n + N_CHILD);
            if (child && !own_tree_plain(child, t, 0)) break;
            own_node_step(c, n, t); if (child) own_tree_step(c, child, t);
            n = hle_l(n + N_NEXT); done = 1;
        }
        if (!done) {                                                    /* one with a routine of its own: that is called between the two halves, and after them */
            if (!own_node_known(n, t)) return 0;
            own_node_begin(c, n, t); own_wl(bp, (int32_t)hle_l(n + N_PARENT));
            return own_goto(c, hle_w(n + N_FLAGS) & 2 ? 0x015fcd : 0x015c4d);
        }
        own_wl(at, (int32_t)n);
        return own_goto(c, n ? 0x015763 : 0x01601f);
    }
    case 0x015c7c: OWN_CHECKED(bp + 0x63, 0); own_node_end(own_arg(bp, 0x63)); c->cycles += OWN_NODE_CYCLES; return own_goto(c, 0x015f9e);
    case 0x015fcd: {                                                    /* a node is done: its children, then its next brother */
        const uint32_t at = bp + 0x63, n = own_arg(at, 0), child = hle_l(n + N_CHILD), next = hle_l(n + N_NEXT); const int32_t t = (int32_t)own_arg(at, 2);
        if (child && !own_tree_plain(child, t, 0)) return 0;
        OWN_CHECKED(bp + 0x67, 0);
        if (child) own_tree_step(c, child, t);
        own_wl(at, (int32_t)next); c->cycles += 150;
        return own_goto(c, next ? 0x015763 : 0x01601f);
    }
    case 0x0173a0: {                                                    /* a scene's nodes, [bp] counts them: move every tree, list what is to be seen */
        const uint32_t scene = own_arg(bp, 0x16), nodes = hle_l(scene + 0x1a), list = hle_l(scene + 0x18); const int32_t count = own_l(scene + 0x14), t = own_l(scene + 2); int32_t i = (int32_t)own_arg(bp, 0);
        int done = 0; OWN_CHECKED(bp + 0x13, 0); OWN_RESET(); OWN_AS_FAR(bp);
        for (; i < count; i++, done = 1) {
            const uint32_t n = nodes + (uint32_t)i * N_SIZE;
            if (!(hle_w(n + N_FLAGS) & 1)) continue;
            if (!hle_l(n + N_PARENT)) {
                if (!own_tree_plain(n, t, 0)) break;                    /* (a tree's first node has no brothers) */
                own_tree_step(c, n, t);
            }
            if (hle_w(n + N_EVENTS) & 0x4000) { own_wl(bp, i); own_wl(bp + 2, (int32_t)n); OWN_COUNTS(i + 1, own_moved, own_hidden); return own_goto(c, 0x017402); }
            if (!(hle_w(n + N_FLAGS) & 2)) { const uint32_t k = hle_l(scene + 0x16); own_wl(scene + 0x16, (int32_t)(k + 1)); own_wl(list + 2 * k, (int32_t)n); }
        }
        if (!done) return 0;
        own_wl(bp, i); OWN_COUNTS(i, own_moved, own_hidden);
        return own_goto(c, i < count ? 0x0173a0 : 0x017457);
    }
    case 0x0174a1: {                                                    /* and those of them that are pictures go to the scene's layer */
        const uint32_t scene = own_arg(bp, 0x16), layer = hle_l(scene + 0x0e), list = hle_l(scene + 0x18), row = hle_l(layer + 0x2d); const int32_t count = own_l(scene + 0x16);
        OWN_CHECKED(bp + 0x13, 0); OWN_COUNTS(count, 0, 0);
        for (int32_t i = (int32_t)own_arg(bp, 0); i < count; i++) {
            const uint32_t n = hle_l(list + 2u * (uint32_t)i);
            if (!(hle_w(n + N_FLAGS) & 4)) continue;
            const uint16_t k = hle_w(layer + 0x2a); own_w(layer + 0x2a, (uint16_t)(k + 1)); own_wl(row + (uint32_t)((int32_t)(int16_t)k * 2), (int32_t)n); c->cycles += 550;
        }
        return own_goto(c, 0x017501);
    }
    case 0x01a4de: {                                                    /* a layer's pictures, [bp] counts them: draw the plain ones up to the first that is not */
        const uint32_t layer = own_arg(bp, 0x0b), row = hle_l(layer + 0x2d); const int32_t count = (int16_t)hle_w(layer + 0x2a); int32_t i = (int32_t)own_arg(bp, 0), fade, tint; int done = 0;
        OWN_CHECKED(bp + 8, 0); OWN_AS_FAR(bp); OWN_RESET();
        for (; i < count; i++, done++) {
            const uint32_t n = hle_l(row + 2u * (uint32_t)i);
            if (hle_w(n) >> 11 & 3) { if ((hle_w(n) >> 11 & 3) == 3) continue; break; }
            if (hle_l(n + N_ROUTINE) || hle_l(n + N_TEXT) || own_draw(n, sp - 0x44 + 0x0f, &fade, &tint) != DRAW_DONE) break;
            c->cycles += 5600;
        }
        if (!done) return 0;
        own_wl(bp, i); OWN_COUNTS(done, own_seen, own_turned);
        return own_goto(c, i < count ? 0x01a4de : 0x01a55d);
    }
    case 0x0162d8: {                                                    /* one picture, after its own routine has been asked */
        const uint32_t n = own_arg(bp, 0x43); int32_t fade, tint;
        OWN_CHECKED(bp + 0x40, 0); OWN_RESET();
        const int r = own_draw(n, bp + 0x0f, &fade, &tint);
        if (r == DRAW_NOT) return 0;
        OWN_COUNTS(own_seen, own_turned, 0); own_wl(bp + 0x0b, fade); own_wl(bp + 0x0d, tint); c->cycles += 4900;
        return own_goto(c, r == DRAW_PIECES ? 0x0165da : r == DRAW_ZOOMED ? 0x016625 : 0x016641);
    }
    case 0x07aa58: {                                                    /* is this one of the screens that go dark sooner? */
        const uint32_t list = TABLE(0x095c1du); const uint16_t screen = RAM(0x494), n = RAM((bp + 1) & 0xffff); uint16_t i = RAM((bp + 2) & 0xffff);
        if ((int16_t)i >= (int16_t)n) return 0;
        OWN_CHECKED(0, 0);
        for (; (int16_t)i < (int16_t)n; i++, c->cycles += 90) if (hle_w(list + i) == screen) RAM(bp) = 4;
        RAM((bp + 2) & 0xffff) = n;
        return own_goto(c, 0x07aa74);
    }
    case 0x0911bf: case 0x091287: {                                     /* 64-bit: what is left of a division, and its result */
        const uint64_t a = arg64(sp, 3), b = arg64(sp, 7);
        if (!b || (a | b) >> 63) return 0;
        OWN_CHECKED(sp + 11, 4); c->cycles += 2300; return own_ret(c, 4, lpc == 0x0911bf ? a % b : a / b);
    }
    case 0x059486: case 0x0594be: {                                     /* a place, as nothing has moved it, or as another */
        const uint32_t from = lpc == 0x059486 ? TABLE(0x095ec6u) : own_arg(sp, 5), to = own_arg(sp, 3); const OwnPlace m = own_place(from);
        OWN_CHECKED(sp + 7, 0); own_put_place(to, &m); c->cycles += 1950; return own_ret(c, 0, 0);
    }
    case 0x04500d: {                                                    /* a sprite for a cel; from scratch if asked to */
        const uint32_t s = own_arg(sp, 3); const uint16_t cel = RAM((sp + 5) & 0xffff);
        if (own_set_of(cel) < 0) return 0;
        OWN_CHECKED(sp + 7, 0);
        if (RAM((sp + 6) & 0xffff)) { for (unsigned i = 0; i < 15; i++) own_w(s + i, 0); own_w(s + 0x0b, 0x0800); own_w(s + 0x0d, 0x0d00); own_w(s + 0x0e, 2); c->cycles += 850; }
        own_cel(s, cel); c->cycles += 930; return own_ret(c, 0, 0);
    }
    case 0x00f0bf: { const int set = RAM((sp + 8) & 0xffff) == 0xffff ? -1 : own_set_of(RAM((sp + 8) & 0xffff)); if (set < 0) return 0; OWN_CHECKED(sp + 9, 0); own_piece(0x0df6u + 0x28u * (uint32_t)set, own_arg(sp, 3), RAM((sp + 5) & 0xffff), own_arg(sp, 6)); c->cycles += 1500; return own_ret(c, 0, 0); }
    case 0x077ff4: {                                                    /* the set a picture's name stands for; the name is left without it */
        const uint32_t p = own_arg(sp, 3); const uint16_t name = hle_w(p); const int set = name == 0xffff ? -1 : own_set_of(name);
        if (set < 0) return 0;
        OWN_CHECKED(sp + 3, 1);
        if (name & 0x8000) own_w(p, name & 0xff);
        c->cycles += name & 0x8000 ? 470 : 75; return own_ret(c, 1, (uint32_t)set);
    }
    case 0x00ed23: case 0x00ed7c: case 0x00edd5: {                      /* where a picture is: across, down; and the place of its list */
        uint16_t name = RAM((sp + 3) & 0xffff); const uint32_t tables = own_record_tables(&name); if (!tables) return 0;
        OWN_CHECKED(sp + 3, lpc == 0x00edd5 ? 2 : 1); RAM((sp + 3) & 0xffff) = name; c->cycles += 628;
        if (lpc == 0x00edd5) return own_ret(c, 2, hle_l(tables + 2) + hle_w(hle_l(tables) + name));
        return own_ret(c, 1, hle_w(hle_l(tables + 0x0a) + (uint16_t)(hle_w(hle_l(tables + 8) + name) + (lpc == 0x00ed23 ? 1 : 2))));
    }
    case 0x00e4cc: {                                                    /* all of its record */
        uint16_t name = RAM((sp + 3) & 0xffff), o[11]; const uint32_t tables = own_record_tables(&name), to = own_arg(sp, 4); if (!tables) return 0;
        const int kind = own_record(tables, name, o); if (kind < 0) return 0;
        OWN_CHECKED(sp + 3, 1); RAM((sp + 3) & 0xffff) = name;
        for (unsigned i = 0; i < own_record_words[kind]; i++) own_w(to + i, o[i]);
        c->cycles += 1360; return own_ret(c, 1, (uint32_t)kind);
    }
    case 0x03e1a6: {                                                    /* a sprite for it, if it is a plain picture */
        uint16_t name = RAM((sp + 3) & 0xffff), o[11]; const uint32_t tables = own_record_tables(&name), s = own_arg(sp, 4); if (!tables) return 0;
        const int kind = own_record(tables, name, o); if (kind < 0 || (kind == 1 && own_set_of(o[3]) < 0)) return 0;
        OWN_CHECKED(sp + 3, 1); c->cycles += 1450;
        if (kind != 1) return own_ret(c, 1, 0);
        for (unsigned i = 0; i < 15; i++) own_w(s + i, 0);
        own_w(s + 0x0b, 0x0800); own_w(s + 0x0d, 0x0d00); own_w(s + 0x0e, 2); own_cel(s, o[3]);
        own_w(s + 9, o[1]); own_w(s + 0x0a, o[2]);
        own_field(s + 0x0b, 0x3fff, (uint32_t)(o[9] & 3) << 12 | ((uint32_t)own_zoom_step((int32_t)(int16_t)o[5] * 16) & 0x3f) << 6 | ((uint32_t)((int16_t)o[4] >> 6) & 0x3f));
        own_field(s + 0x0d, 0x01ff, (uint32_t)(o[6] & 0x7f) << 2 | (o[9] >> 4 & 3)); own_w(s + 0x0c, (uint16_t)((o[7] & 0xff) | o[8] << 8));
        c->cycles += 2300; return own_ret(c, 1, 1);
    }
    case 0x05b585: { uint16_t left; OWN_CHECKED(sp + 7, 1); c->cycles += 260 + 90u * (unsigned)own_text_left(own_arg(sp, 3), own_arg(sp, 5), &left); return own_ret(c, 1, left); }
    case 0x05b612: {                                                    /* and where its first line is, by how many there are */
        const uint32_t q = own_arg(sp, 3); uint32_t p = own_arg(sp, 5); const unsigned align = hle_w(q + 7) >> 7 & 3; int16_t n = 1; uint16_t w;
        if (align > 1) return 0;
        OWN_CHECKED(sp + 7, 1);
        for (; (w = hle_w(p)) != 0 && w != 0xf001; p++, c->cycles += 95) if (w == 0xf000) n++;
        c->cycles += 200; return own_ret(c, 1, align ? (uint16_t)((int16_t)((int16_t)(hle_w(q + 0x0d) + hle_w(q + 0x0f)) * (1 - n)) >> 1) : 0);
    }
    case 0x05b754: {                                                    /* letters, up to a command or the last one to be seen yet; the sprite is at [bp + 6] */
        const uint32_t q = own_arg(bp, 0x1a); uint32_t p = own_arg(bp, 0); const int slow = (int16_t)hle_w(q + 0x14) > 0; int done = 0;
        OWN_CHECKED(bp + 0x17, 0); OWN_AS_FAR(bp);
        for (uint16_t w; own_letter(w = hle_w(p)) && !(slow && (int16_t)RAM((bp + 2) & 0xffff) <= 0); p++, done = 1) {
            uint16_t *f = RAMP(bp);                                     /* its frame: 2 letters left, 3 and 4 where, 5 the colours, 6 the sprite */
            f[0x0f] = (uint16_t)(hle_w(q + 8) + f[3]); f[0x10] = (uint16_t)(hle_w(q + 9) + f[4]); f[0x12] = (uint16_t)(((w - 1) & 0xff) | f[5] << 8); f[0x15] = w;
            hle_sprite(bp + 6);
            f[3] = (uint16_t)(f[3] + hle_w(q + 0x0c) + hle_w(q + 0x0e)); f[2]--; c->cycles += 560;
        }
        if (!done) return 0;
        own_wl(bp, (int32_t)p); return own_goto(c, 0x05b754);
    }
    case 0x01b5bf: { const uint32_t o = own_arg(sp, 3); if ((hle_w(o + I_FLAGS) & 1) && !own_item_known(o)) return 0; OWN_CHECKED(sp + 7, 0); own_item_step(c, o, (int32_t)own_arg(sp, 5)); return own_ret(c, 0, 0); }
    case 0x01a0a3: case 0x01a107: case 0x01a16a: {                      /* a layer's items, [bp] counts them: on to the next one there is something to do with */
        const uint32_t layer = own_arg(bp, 0x30); const int32_t from = (int32_t)own_arg(bp, 0), i = own_item_next(layer, from, lpc == 0x01a0a3 ? ITEMS_FREE : lpc == 0x01a107 ? ITEMS_TOLD : ITEMS_AGAIN);
        if (i == from) return 0;
        OWN_CHECKED(bp + 0x2d, 0); OWN_AS_FAR(bp); own_wl(bp, i); c->cycles += 500u * (uint32_t)(i - from);
        return own_goto(c, i < (int16_t)hle_w(layer + L_COUNT) ? lpc : lpc == 0x01a0a3 ? 0x01a103 : lpc == 0x01a107 ? 0x01a162 : 0x01a1da);
    }
    case 0x01a1fd: {                                                    /* its marks that are in use are drawn too */
        const uint32_t layer = own_arg(bp, 0x30), marks = hle_l(layer + L_MARKS); const int32_t n = own_l(marks + M_COUNT);
        OWN_CHECKED(bp + 0x2d, 0);
        for (int32_t i = (int32_t)own_arg(bp, 0); i < n; i++, c->cycles += 600) { const uint32_t k = hle_l(marks + M_LIST) + (uint32_t)i * M_SIZE; if (hle_w(k + 5)) own_show(layer, k); }
        return own_goto(c, 0x01a272);
    }
    case 0x009095: {                                                    /* the timer, 2000 times a second: a random number is thrown away and a counter goes on */
        const uint16_t touch = RAM(0x0f17);
        if (c->rd(c, 0x78a2) == 0xff00 || (c->rd(c, 0x7a00) & 0x8000) || (c->rd(c, 0x7a08) & 0x8000) || !(c->rd(c, 0x7a10) & 0x8000) || (c->rd(c, 0x7b85) & 0x4000)) return 0;
        if ((touch & 0xc000) == 0x8000 || (touch & 0xd000) == 0xd000) return 0;         /* the touch chip is being read */
        own_wl(0x060e, (int32_t)(own_arg(0x060e, 0) * 0x41c64e6du + 0x3039u)); RAM(0x0f23)++;
        c->wr(c, 0x7a10, c->rd(c, 0x7a10) | 0x8000); c->wr(c, 0x7a18, c->rd(c, 0x7a18) | 0x8000);
        c->cycles += 480; return own_goto(c, 0x0090d9);                 /* its last instruction: back to what was going on */
    }
    default: return 0;
    }
}

#ifndef SMART_OWN_CHECK
static inline int own_hook(UnspCore *c, uint32_t lpc) { return own_do(c, lpc); }
#else
/* ours, then the game's from the same state, then the two compared: the game's memory (but for the stack below what the routine's caller keeps), the results, and
 * the time each took. The game goes on with its own routine's work, so one difference does not lead to more. */
#include <stdio.h>
#include <stdlib.h>
typedef struct { uint32_t pc; uint64_t calls, not_ours, bad, theirs, ours, instr; } OwnCount;
static OwnCount own_counts[64]; static int own_busy; static double own_fit[64][20];
#ifndef OWN_CHECK_LIMIT
#define OWN_CHECK_LIMIT 20000000
#endif
EXPORT void sm_own_fit(double *o) { memcpy(o, own_fit, sizeof own_fit); }
static void own_ram(uint16_t *to) { memcpy(to, RAMP(0), 0x5000); memcpy(to + 0x2800, RAMP(0x2800), 0x9000); }
static void own_ram_back(const uint16_t *from) { memcpy(RAMP(0), from, 0x5000); memcpy(RAMP(0x2800), from + 0x2800, 0x9000); }
static int own_hook(UnspCore *c, uint32_t lpc)
{
    static uint16_t before[0x7000], ours[0x7000], theirs[0x7000];
    OwnCount *k = own_counts;
    if (own_busy) return 0;
    if (lpc == 0x009095 || lpc == 0x03fd4c) return own_do(c, lpc);                         /* it works on the chip's own registers, which cannot be put back: the plays' results have to tell */
    while (k->pc && k->pc != lpc) k++;
    UnspCore was = *c; own_ram(before); own_skip_to = 0; own_nret = 0; own_key = 0;
    if (!own_do(c, lpc)) {
        own_ram(ours); const uint32_t dead = was.r[U_SP] & 0xffff;               /* (below the stack is nobody's) */
        for (uint32_t i = 0; i < 0x7000; i++) if (before[i] != ours[i] && !(i <= dead && i + 0x300 >= dead)) { fprintf(stderr, "OWN %06x changed %04x and gave up\n", lpc, i); break; }
        own_ram_back(before);
        for (int i = 0; k->pc == 0 && i < 1; i++) { static const uint32_t all[] = { OWN_HOOKS }; for (unsigned j = 0; j < sizeof all / sizeof all[0]; j++) if (all[j] == lpc) k->pc = lpc; }
        if (k->pc) k->not_ours++;
        *c = was; return 0;
    }
    k->pc = lpc; k->calls++;
    const UnspCore we = *c; const uint32_t to = unsp_lpc(c), sp = c->r[U_SP] & 0xffff; own_ram(ours);
    k->ours += c->cycles - was.cycles;
    *c = was; own_ram_back(before); c->sirq = 0; own_busy = 1; uint64_t n = 0;
    do { unsp_run(c, 1); n++; } while (n < OWN_CHECK_LIMIT && (unsp_lpc(c) != to || (c->r[U_SP] & 0xffff) != sp || (own_key && (RAM(own_key) != ours[own_key] || RAM(own_key + 1) != ours[own_key + 1]))));
    own_busy = 0; own_ram(theirs); own_n[0] = 1;
    { static double (*fit)[20]; if (!fit) fit = own_fit; double *f = fit[k - own_counts], y = (double)(c->cycles - was.cycles); for (int i = 0; i < 4; i++) { for (int j = 0; j < 4; j++) f[4 * i + j] += own_n[i] * own_n[j]; f[16 + i] += own_n[i] * y; own_n[i] = 0; } } c->sirq = was.sirq; c->limit = was.limit; c->stop = was.stop;
    k->theirs += c->cycles - was.cycles; k->instr += n;
    int bad = n >= OWN_CHECK_LIMIT ? 0x10000 : -1;
    for (int i = 0; i < own_nret && bad < 0; i++) if ((c->r[1 + i] & 0xffff) != (we.r[1 + i] & 0xffff)) bad = 0x20000 + i;
    for (uint32_t i = 0; i < 0x7000 && bad < 0; i++) if (ours[i] != theirs[i] && !(i < own_skip_to && i + 0x300 >= own_skip_to)) bad = (int)i;
    if (bad >= 0) {
        if (k->bad++ < 4) fprintf(stderr, "OWN %06x differs at %x: theirs %04x ours %04x before %04x (to %06x, sp %04x bp %04x)\n", lpc, bad, bad < 0x7000 ? theirs[bad] : bad >= 0x20000 ? c->r[1 + bad - 0x20000] & 0xffff : 0,
            bad < 0x7000 ? ours[bad] : bad >= 0x20000 ? we.r[1 + bad - 0x20000] & 0xffff : 0, bad < 0x7000 ? before[bad] : 0, to, was.r[U_SP] & 0xffff, was.r[U_BP] & 0xffff);
    }
    return 1;
}
/* call one of the game's routines with these words on the stack, as the game would, with every routine of ours on the way checked: for made-up data. How many instructions, 0 if it did not return */
EXPORT int sm_own_call(uint32_t pc, int n, const uint16_t *args)
{
    UnspCore *c = &LC; const UnspCore was = *c; uint32_t sp = 0x2700; int k = 0;
    for (int i = 0; i < n; i++) RAM(sp + 3 + i) = args[i];
    RAM(sp + 1) = 0x3f; RAM(sp + 2) = 0xfff0;                           /* back to 0x3ffff0, where there is nothing */
    c->r[U_SP] = sp; c->r[U_BP] = 0x2780; c->r[U_SR] = pc >> 16; c->r[U_PC] = pc & 0xffff; c->sirq = 0;
    while (k < 100000 && unsp_lpc(c) != 0x3ffff0) { unsp_run(c, 1); k++; }
    *c = was; return k < 100000 ? k : 0;
}
EXPORT void sm_own_poke(uint32_t a, int n, const uint16_t *v) { for (int i = 0; i < n; i++) RAM(a + i) = v[i]; }
EXPORT int sm_own_counts(uint64_t *o) { int n = 0; for (; own_counts[n].pc; n++) { o[7 * n] = own_counts[n].pc; o[7 * n + 1] = own_counts[n].calls; o[7 * n + 2] = own_counts[n].not_ours; o[7 * n + 3] = own_counts[n].bad; o[7 * n + 4] = own_counts[n].theirs; o[7 * n + 5] = own_counts[n].ours; o[7 * n + 6] = own_counts[n].instr; } return n; }
#endif
#endif
