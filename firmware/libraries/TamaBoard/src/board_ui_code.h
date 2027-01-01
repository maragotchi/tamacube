// The code of board_ui.h, for each app's ui.cpp: after its screen.h (screenPush, screenBand) and its fonts.
#pragma once
#include <esp_heap_caps.h>

#include "board_loading.h"
#include "board_menu_look.h"
#include "board_ui.h"

static_assert(UI_SHEET_X == MENU_SHEET_X && UI_SHEET_W == MENU_SHEET_W && UI_SHEET_X <= BOARD_LOADING_X &&
                  UI_SHEET_X + UI_SHEET_W >= BOARD_LOADING_X + BOARD_LOADING_BAR_W,
              "uiPush sends the sheet's columns: the menus and the loading screen's words must lie in them");

static uint16_t *target = nullptr;
static int targetHeight = UI_H;

// The 1.54's larger menus, as in the Tamagotchi app's ui.cpp: there the menus' sheet of 384 x 384 is the whole screen. Every position and size
// is made a quarter larger on its way into the canvas (384 -> 480), on even places so that an edge is a whole pixel of the LCD.
#ifdef TAMA_BOARD_LCD154
constexpr int FONT_PX = 2;  // canvas pixels for one of the font's: halved, one pixel of the LCD again
static bool enlarged = true;  // not for the loading screen's words nor for a strip beside a game's picture
static int place(int v) {     // a position of the menus on the canvas (both ways: the sheet is square)
  return enlarged ? (((v - MENU_SHEET_X) * 5 + 4) >> 3) * 2 : v;
}
static void placeRect(int &x, int &y, int &w, int &h) {  // by its edges: what touches in the menus touches here
  const int x0 = place(x), y0 = place(y);
  w = w > 0 ? max(2, place(x + w) - x0) : 0;
  h = h > 0 ? max(2, place(y + h) - y0) : 0;
  x = x0;
  y = y0;
}
static void placeRound(int &x, int &y, int &w, int &h, int &radius) {  // by its size: a circle stays one
  x = place(x);
  y = place(y);
  if (enlarged) {
    w = ((w * 5 + 4) >> 3) * 2;
    h = ((h * 5 + 4) >> 3) * 2;
    radius = min(radius * 5 / 4, min(w, h) / 2);
  }
}
#endif

uint16_t *uiCanvasAlloc() {
  return (uint16_t *)heap_caps_malloc((size_t)UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
}
void uiCanvasFree(uint16_t *canvas) {
  if (canvas == target)
    target = nullptr;
  free(canvas);
}
// The C key's hold box (board_menu.h): its corner drawn again on the menu's canvas and pushed.
void menuHoldRedraw() {
  if (target && targetHeight == UI_H && menuLookCKeyRedraw())
    uiPush(target, MENU_HOLD_ROWS_TOP, MENU_HOLD_ROWS_BOTTOM - MENU_HOLD_ROWS_TOP, MENU_HOLD_COLS_LEFT, MENU_HOLD_COLS_RIGHT - MENU_HOLD_COLS_LEFT);
}

void uiSetTarget(uint16_t *canvas, int height) {
  target = canvas;
  targetHeight = height;
#ifdef TAMA_BOARD_LCD154
  enlarged = height == UI_H;
#endif
  uiClipRows(0, height);
}

void uiPush(const uint16_t *canvas, int y0, int h, int x0, int w) {
#ifdef TAMA_BOARD_LCD154
  const int x1 = constrain(place(x0 + w), 0, UI_W), y1 = constrain(place(y0 + h), 0, UI_H);
  x0 = constrain(place(x0), 0, UI_W);
  y0 = constrain(place(y0), 0, UI_H);
  w = x1 - x0;
  h = y1 - y0;
#endif
  screenPush(canvas + (size_t)y0 * UI_W + x0, UI_W, x0, y0, w, h);
}

uint16_t uiBlend(uint16_t a, uint16_t b, int t) {
  const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ar * (16 - t) + br * t) >> 4) << 11) | (((ag * (16 - t) + bg * t) >> 4) << 5) |
                    ((ab * (16 - t) + bb * t) >> 4));
}

static int clipTop = 0, clipBottom = UI_H;

int uiClipTop() {
  return clipTop;
}
int uiClipBottom() {
  return clipBottom;
}

#ifdef TAMA_BOARD_LCD154
void uiClipCanvasRows(int y0, int y1) {
  clipTop = max(0, y0);
  clipBottom = min(targetHeight, y1);
}
bool uiRowsDrawn(int y, int h) {
  return place(y) < clipBottom && place(y + h) > clipTop;
}
#endif

void uiClipRows(int y0, int y1) {
#ifdef TAMA_BOARD_LCD154
  y0 = place(y0);
  y1 = place(y1);
#endif
  clipTop = max(0, y0);
  clipBottom = min(targetHeight, y1);
}

static int clipLeft = 0, clipRight = UI_W;  // the columns drawn: uiClipCols

void uiClipCols(int x0, int x1) {
#ifdef TAMA_BOARD_LCD154
  x0 = place(x0);
  x1 = place(x1);
#endif
  clipLeft = max(0, x0);
  clipRight = min(UI_W, x1);
}

static inline void blendPixel(int x, int y, uint16_t colour, int t) {
  if ((unsigned)x >= UI_W || x < clipLeft || x >= clipRight || y < clipTop || y >= clipBottom || t <= 0)
    return;
  uint16_t *p = target + y * UI_W + x;
  *p = t >= 16 ? colour : uiBlend(*p, colour, t);
}

// `n` pixels of a row from (x, y) on, two at a time; what lies outside the clip is left out.
static void fillSpan(int x, int y, int n, uint16_t colour) {
  const int x0 = max(x, clipLeft), x1 = min(x + n, clipRight);
  if (x1 <= x0 || y < clipTop || y >= clipBottom)
    return;
  uint16_t *p = target + y * UI_W + x0, *const end = p + (x1 - x0);
  if ((uintptr_t)p & 2)
    *p++ = colour;
  for (const uint32_t two = colour | (uint32_t)colour << 16; p + 1 < end; p += 2)
    *(uint32_t *)p = two;
  if (p < end)
    *p = colour;
}

#ifdef TAMA_BOARD_LCD154
void uiPicture(int x, int y, int w, int h, const uint16_t *pixels) {
  int x0 = x, y0 = y, wide = w, high = h;
  placeRect(x0, y0, wide, high);
  for (int j = max(0, clipTop - y0); j < min(high, clipBottom - y0); j++) {
    const uint16_t *const from = pixels + (size_t)(j * h / high) * w;
    uint16_t *const row = target + (y0 + j) * UI_W + x0;
    for (int i = max(0, clipLeft - x0); i < min(wide, clipRight - x0); i++)
      row[i] = from[i * w / wide];
  }
}
#endif

void uiFillRect(int x, int y, int w, int h, uint16_t colour) {
#ifdef TAMA_BOARD_LCD154
  placeRect(x, y, w, h);
#endif
  for (int j = max(y, clipTop); j < min(y + h, clipBottom); j++)
    fillSpan(x, j, w, colour);
}

// ---- shapes ---------------------------------------------------------------------------------------------------------------

// How much (0..16) of pixel (px, py) a rounded rectangle covers, sampled 4x4.
static int roundRectCoverage(float px, float py, float x0, float y0, float x1, float y1, float r) {
  int n = 0;
  for (int sy = 0; sy < 4; sy++) {
    for (int sx = 0; sx < 4; sx++) {
      const float X = px + (sx + 0.5f) / 4, Y = py + (sy + 0.5f) / 4;
      if (X < x0 || X > x1 || Y < y0 || Y > y1)
        continue;
      const float cx = X < x0 + r ? x0 + r : X > x1 - r ? x1 - r : X;
      const float cy = Y < y0 + r ? y0 + r : Y > y1 - r ? y1 - r : Y;
      const float dx = X - cx, dy = Y - cy;
      if (dx * dx + dy * dy <= r * r)
        n++;
    }
  }
  return n;
}

// The coverage of one corner of a rounded rectangle of this radius, worked out once: sampling every corner pixel 4x4 on every draw
// was most of a menu redraw in the Tamagotchi app (its ui.cpp has the same). The four corners are mirror images of each other. All in
// PSRAM, the list of tables too: this app's internal RAM has nothing to spare.
constexpr int CORNER_TABLE_MAX_RADIUS = 40;
static const uint8_t *cornerTable(int radius) {
  static uint8_t **tables = nullptr;
  if (!tables)
    tables = (uint8_t **)heap_caps_calloc(CORNER_TABLE_MAX_RADIUS + 1, sizeof *tables, MALLOC_CAP_SPIRAM);
  if (!tables)
    return nullptr;
  if (!tables[radius]) {
    uint8_t *t = (uint8_t *)heap_caps_malloc((size_t)radius * radius, MALLOC_CAP_SPIRAM);
    if (!t)
      return nullptr;
    for (int j = 0; j < radius; j++) {
      for (int i = 0; i < radius; i++)
        t[j * radius + i] = (uint8_t)roundRectCoverage(i, j, 0, 0, 2 * radius + 2, 2 * radius + 2, radius);
    }
    tables[radius] = t;
  }
  return tables[radius];
}

// How much (0..16) of pixel (i, j) a w x h rounded rectangle with its corner at (0, 0) covers. -1: no table for it, sample it.
static int roundCoverage(int i, int j, int w, int h, int radius) {
  if (i < 0 || j < 0 || i >= w || j >= h)
    return 0;
  const int ci = i < radius ? i : i >= w - radius ? w - 1 - i : -1;
  const int cj = j < radius ? j : j >= h - radius ? h - 1 - j : -1;
  if (ci < 0 || cj < 0)
    return 16;
  const uint8_t *t = radius <= CORNER_TABLE_MAX_RADIUS && 2 * radius <= w && 2 * radius <= h ? cornerTable(radius) : nullptr;
  return t ? t[cj * radius + ci] : -1;
}

void uiFillRound(int x, int y, int w, int h, int radius, uint16_t colour, int alpha) {
#ifdef TAMA_BOARD_LCD154
  placeRound(x, y, w, h, radius);
#endif
  const uint8_t *corner = alpha >= 16 && radius > 0 && radius <= CORNER_TABLE_MAX_RADIUS && 2 * radius <= w && 2 * radius <= h ? cornerTable(radius) : nullptr;
  if (corner) {  // a menu's bar: whole rows, only the corners a pixel at a time
    for (int j = max(0, clipTop - y); j < min(h, clipBottom - y); j++) {
      const int cj = j < radius ? j : j >= h - radius ? h - 1 - j : -1;
      const int side = cj < 0 ? 0 : radius;
      fillSpan(x + side, y + j, w - 2 * side, colour);
      for (int i = 0; i < side; i++) {
        blendPixel(x + i, y + j, colour, corner[cj * radius + i]);
        blendPixel(x + w - 1 - i, y + j, colour, corner[cj * radius + i]);
      }
    }
    return;
  }
  const float x0 = x, y0 = y, x1 = x + w, y1 = y + h;
  const int j0 = max(0, clipTop - y), j1 = min(h, clipBottom - y);
  for (int j = j0; j < j1; j++) {
    for (int i = 0; i < w; i++) {
      int coverage = roundCoverage(i, j, w, h, radius);
      if (coverage < 0)
        coverage = roundRectCoverage(x + i, y + j, x0, y0, x1, y1, radius);
      if (coverage)
        blendPixel(x + i, y + j, colour, coverage * alpha / 16);
    }
  }
}

void uiStrokeRound(int x, int y, int w, int h, int radius, int thickness, uint16_t colour, int alpha) {
#ifdef TAMA_BOARD_LCD154
  placeRound(x, y, w, h, radius);
#endif
  const int innerRadius = radius > thickness ? radius - thickness : 0;
  const int j0 = max(0, clipTop - y), j1 = min(h, clipBottom - y);
  for (int j = j0; j < j1; j++) {
    for (int i = 0; i < w; i++) {
      const bool insideA = i >= thickness + radius && i < w - thickness - radius && j >= thickness && j < h - thickness;
      const bool insideB = j >= thickness + radius && j < h - thickness - radius && i >= thickness && i < w - thickness;
      if (insideA || insideB)
        continue;  // far from the outline
      int outer = roundCoverage(i, j, w, h, radius);
      if (outer < 0)
        outer = roundRectCoverage(x + i, y + j, x, y, x + w, y + h, radius);
      int inner = roundCoverage(i - thickness, j - thickness, w - 2 * thickness, h - 2 * thickness, innerRadius);
      if (inner < 0)
        inner = roundRectCoverage(x + i, y + j, x + thickness, y + thickness, x + w - thickness, y + h - thickness, innerRadius);
      const int coverage = outer - inner;
      if (coverage > 0)
        blendPixel(x + i, y + j, colour, coverage * alpha / 16);
    }
  }
}

// A tick box, as in the Tamagotchi app's ui.cpp.
void uiTickBox(int x, int y, int size, bool ticked, uint16_t colour) {
  uiStrokeRound(x, y, size, size, 5, 2, colour);
  if (!ticked)
    return;
#ifdef TAMA_BOARD_LCD154
  int high = size, radius = 5;
  placeRound(x, y, size, high, radius);
#endif
  const float ax = size * 0.24f, ay = size * 0.52f, bx = size * 0.43f, by = size * 0.71f, cx = size * 0.77f, cy = size * 0.30f, thick = size * 0.065f;
  auto from = [](float px, float py, float x0, float y0, float x1, float y1) {  // how far a point is from a line's nearest part
    const float dx = x1 - x0, dy = y1 - y0;
    const float t = constrain(((px - x0) * dx + (py - y0) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return hypotf(px - x0 - t * dx, py - y0 - t * dy);
  };
  for (int j = max(0, clipTop - y); j < min(size, clipBottom - y); j++) {
    for (int i = 0; i < size; i++) {
      const float away = min(from(i + 0.5f, j + 0.5f, ax, ay, bx, by), from(i + 0.5f, j + 0.5f, bx, by, cx, cy));
      blendPixel(x + i, y + j, colour, (int)(constrain(thick + 0.5f - away, 0.0f, 1.0f) * 16));
    }
  }
}

// ---- text -----------------------------------------------------------------------------------------------------------------

static const UiFont &fontOf(UiFontId id) {
  return id == UI_FONT_SMALL ? uif_S : id == UI_FONT_BODY ? uif_B : uif_H;
}

static uint32_t nextCodePoint(const char **s) {
  const uint8_t *p = (const uint8_t *)*s;
  uint32_t c = *p++;
  if (c >= 0xF0 && p[0] && p[1] && p[2]) {
    c = ((c & 7) << 18) | ((p[0] & 63) << 12) | ((p[1] & 63) << 6) | (p[2] & 63);
    p += 3;
  } else if (c >= 0xE0 && p[0] && p[1]) {
    c = ((c & 15) << 12) | ((p[0] & 63) << 6) | (p[1] & 63);
    p += 2;
  } else if (c >= 0xC0 && p[0]) {
    c = ((c & 31) << 6) | (p[0] & 63);
    p += 1;
  }
  *s = (const char *)p;
  return c;
}

static const UiGlyph *findGlyph(const UiFont &f, uint32_t codePoint) {
  int lo = 0, hi = f.n - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const uint32_t v = f.g[mid].cp;
    if (v == codePoint)
      return &f.g[mid];
    if (v < codePoint)
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  return NULL;
}

static const UiGlyph *glyphOrSubstitute(const UiFont &f, uint32_t codePoint) {
  const UiGlyph *g = findGlyph(f, codePoint);
  if (!g && codePoint >= 0x80)
    g = findGlyph(f, 0x2022);  // anything outside the atlas (kanji ...) shows as a dot
  if (!g)
    g = findGlyph(f, '?');
  return g;
}

#ifdef TAMA_BOARD_LCD154
static int textWidth(const UiFont &f, const char *s) {  // on the canvas
  int w = 0;
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g)
      w += g->adv * FONT_PX;
  }
  return w;
}

// Each of the glyph's pixels as a block of 2 x 2 that starts on an even column and row: one whole pixel of the LCD.
static void drawGlyph(const UiFont &f, const UiGlyph *g, int x, int y, uint16_t colour) {
  const int left = (x & ~1) + g->xo * FONT_PX, top = (y & ~1) + g->yo * FONT_PX;
  if (top + g->h * FONT_PX <= clipTop || top >= clipBottom)
    return;  // nothing of it in the rows being drawn
  const uint8_t *bits = f.bits + g->off;
  const int rowBytes = (g->w + 1) / 2;
  for (int j = 0; j < g->h * FONT_PX; j++) {
    for (int i = 0; i < g->w * FONT_PX; i++) {
      const uint8_t v = bits[j / FONT_PX * rowBytes + i / FONT_PX / 2];
      const int a = (i / FONT_PX & 1) ? v >> 4 : v & 15;
      if (a)
        blendPixel(left + i, top + j, colour, (a * 16 + 7) / 15);
    }
  }
}

// From a place on the canvas. The widths are the canvas's too, so a word ends exactly where it should.
static void textOnCanvas(const UiFont &f, int x, int y, const char *s, uint16_t colour) {
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g) {
      drawGlyph(f, g, x, y, colour);
      x += g->adv * FONT_PX;
    }
  }
}

void uiText(UiFontId id, int x, int y, const char *s, uint16_t colour) {
  textOnCanvas(fontOf(id), place(x), place(y), s, colour);
}

int uiTextWidth(UiFontId id, const char *s) {  // in the menus' own pixels
  const int w = textWidth(fontOf(id), s);
  return enlarged ? (w * 4 + 4) / 5 : w;
}

void uiTextCentered(UiFontId id, int centreX, int y, const char *s, uint16_t colour) {
  textOnCanvas(fontOf(id), place(centreX) - textWidth(fontOf(id), s) / 2, place(y), s, colour);
}

void uiTextRight(UiFontId id, int rightX, int y, const char *s, uint16_t colour) {
  textOnCanvas(fontOf(id), place(rightX) - textWidth(fontOf(id), s), place(y), s, colour);
}
#else
static int textWidth(const UiFont &f, const char *s) {
  int w = 0;
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g)
      w += g->adv;
  }
  return w;
}

static void drawGlyph(const UiFont &f, const UiGlyph *g, int x, int y, uint16_t colour) {
  if (y + g->yo + g->h <= clipTop || y + g->yo >= clipBottom)
    return;  // nothing of it in the rows being drawn
  const uint8_t *bits = f.bits + g->off;
  const int rowBytes = (g->w + 1) / 2;
  for (int j = 0; j < g->h; j++) {
    for (int i = 0; i < g->w; i++) {
      const uint8_t v = bits[j * rowBytes + i / 2];
      const int a = (i & 1) ? v >> 4 : v & 15;
      if (a)
        blendPixel(x + g->xo + i, y + g->yo + j, colour, (a * 16 + 7) / 15);
    }
  }
}

void uiText(UiFontId id, int x, int y, const char *s, uint16_t colour) {
  const UiFont &f = fontOf(id);
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g) {
      drawGlyph(f, g, x, y, colour);
      x += g->adv;
    }
  }
}

int uiTextWidth(UiFontId id, const char *s) {
  return textWidth(fontOf(id), s);
}

void uiTextCentered(UiFontId id, int centreX, int y, const char *s, uint16_t colour) {
  uiText(id, centreX - textWidth(fontOf(id), s) / 2, y, s, colour);
}

void uiTextRight(UiFontId id, int rightX, int y, const char *s, uint16_t colour) {
  uiText(id, rightX - textWidth(fontOf(id), s), y, s, colour);
}
#endif

// The loading screen's words (TamaBoard's board_loading.h) in the menus' own font, as in the Tamagotchi app: drawn into a band of
// the panel's width and sent. `target` points where the band's first row would be row BOARD_LOADING_WORDS_TOP of a whole canvas.
bool boardLoadingDrawWords(const char *text) {
  constexpr int TOP = BOARD_LOADING_WORDS_TOP, ROWS = BOARD_LOADING_WORDS_H;
  if (!screenBand())
    return false;
  uint16_t *band = (uint16_t *)heap_caps_calloc((size_t)UI_W * ROWS, 2, MALLOC_CAP_SPIRAM);
  if (!band)
    return false;
  uint16_t *const targetBefore = target;
  const int heightBefore = targetHeight, clipTopBefore = clipTop, clipBottomBefore = clipBottom;
  uiSetTarget(band - (ptrdiff_t)TOP * UI_W);
#ifdef TAMA_BOARD_LCD154
  enlarged = false;
#endif
  uiClipRows(TOP, TOP + ROWS);
  char cut[48];
  menuLookFit(UI_FONT_BODY, text, BOARD_LOADING_BAR_W, cut, sizeof cut);
  uiText(UI_FONT_BODY, BOARD_LOADING_X, BOARD_LOADING_BASELINE, cut, MENU_TEXT);
  uiPush(target, TOP, ROWS);
  uiSetTarget(targetBefore, heightBefore);
#ifdef TAMA_BOARD_LCD154
  uiClipCanvasRows(clipTopBefore, clipBottomBefore);
#else
  uiClipRows(clipTopBefore, clipBottomBefore);
#endif
  free(band);
  return true;
}

bool uiWaitShow(const char *title, const char *line, uint32_t elapsedMs, bool whole) {
  constexpr int TITLE_TOP = MENU_TITLE_Y - 36;  // above the title's tallest letter
  const int top = whole ? TITLE_TOP : MENU_LOADING_BAND_TOP, bottom = MENU_LOADING_BAND_BOTTOM;
  if (!screenBand())
    return false;
  uint16_t *const targetBefore = target;
  const int heightBefore = targetHeight, clipTopBefore = clipTop, clipBottomBefore = clipBottom;
  uiSetTarget(nullptr, UI_H);  // the menus' own places (on the 1.54: their larger ones)
  int rowTop = top, rowBottom = bottom;  // on the canvas
#ifdef TAMA_BOARD_LCD154
  rowTop = place(top);
  rowBottom = place(bottom);
#endif
  uint16_t *band = (uint16_t *)heap_caps_calloc((size_t)UI_W * (rowBottom - rowTop), 2, MALLOC_CAP_SPIRAM);  // (zeroed: the sheet's black)
  if (band) {
    target = band - (ptrdiff_t)rowTop * UI_W;  // where the band's first row would be that row of a whole canvas
    uiClipRows(top, bottom);
    if (whole)
      menuLookTitle(title);
    menuLookLoading(line, 0, 0, elapsedMs, nullptr);
    uiPush(target, top, bottom - top);
  }
  uiSetTarget(targetBefore, heightBefore);
#ifdef TAMA_BOARD_LCD154
  uiClipCanvasRows(clipTopBefore, clipBottomBefore);
#else
  uiClipRows(clipTopBefore, clipBottomBefore);
#endif
  free(band);
  return band != nullptr;
}
