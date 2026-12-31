#include "ui.h"
#include <board_replay.h>

#include "display.h"
#ifdef TAMA_BOARD_LCD154
#include <board_ui_fonts_lcd154.h>  // made at the LCD's own size (tools/ui_font_lcd154.py): the 2.16's letters halved were blurry
constexpr int FONT_PX = 2;           // canvas pixels for one of the font's: the panel's halving makes one LCD pixel of them again
#else
#include "../ui/ui_fonts.h"
constexpr int FONT_PX = 1;
#endif
#include <board_loading.h>
#include <board_menu_look.h>
#include <board_serial.h>

#ifdef TAMA_BOARD_DEVKIT
constexpr int ROWS_PER_PUSH = 9;  // whole 3-row blocks for DevkitPanel's 3x shrink; 480 x 9 still fits the band buffer
#else
constexpr int ROWS_PER_PUSH = 8;  // 480 x 8 pixels fit the display band buffer
#endif

static uint16_t *target = nullptr;

// ---- the 1.54's larger menus --------------------------------------------------------------------------------------------------------
// The menus are laid out on a sheet of 384 x 384 in the middle of the panel, over the game's picture. On the 1.54's small screen that was
// tiny (the owner, 16 December), so there the sheet is the whole screen: every position and size is made a quarter larger on its way into
// the canvas (384 -> 480), on even places so that an edge is a whole LCD pixel. The letters are made at that size (board_ui_fonts_lcd154.h).
// Everywhere else the two are the same and nothing happens here.
#ifdef TAMA_BOARD_LCD154
static bool enlarged = true;  // not for the loading screen, which has its own places on the panel
static int place(int v) {     // a position of the menus on the canvas (both ways: the sheet is square)
  return enlarged ? (((v - MENU_SHEET_X) * 5 + 4) >> 3) * 2 : v;
}
static void placeRows(int &y, int &h) {
  const int y0 = constrain(place(y), 0, UI_H), y1 = constrain(place(y + h), 0, UI_H);
  y = y0;
  h = y1 - y0;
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
#else
static inline void placeRows(int &, int &) {}
static inline void placeRect(int &, int &, int &, int &) {}
static inline void placeRound(int &, int &, int &, int &, int &) {}
#endif

// ---- canvases, whole or a strip (ui.h) ----------------------------------------------------------------------------------------------
struct CanvasInfo {
  uint16_t *base;
  int rows;
};
static CanvasInfo canvases[3];  // the menu's, and a list's own beside it
static int forcedRows = 0;
static int clipTop = 0, clipBottom = UI_H;  // what the drawing below keeps to: the rows asked for (uiClipRows) within the strip
static int userTop = 0, userBottom = UI_H, bandTop = 0, bandBottom = UI_H;
static std::function<void(uint16_t *)> drawAgain;
static int drawDepth = 0;
static bool replaying = false;

static void applyClip() {
  clipTop = max(userTop, bandTop);
  clipBottom = max(clipTop, min(userBottom, bandBottom));
}

// The rows a canvas is drawn in at a time: UI_H for a whole one. 0: not a canvas uiCanvasAlloc gave (a strip's moved pointer).
static int stripRows(const uint16_t *canvas) {
  for (const CanvasInfo &c : canvases) {
    if (c.base && c.base == canvas)
      return forcedRows ? min(forcedRows, c.rows) : c.rows;
  }
  return 0;
}

uint16_t *uiCanvasAlloc() {
  // Whole if there is a piece of memory for it; else the tallest strip that leaves the lists some room (their names, a picture).
  constexpr int HEIGHTS[] = {UI_H, 240, 160, 96, 64, 32, 16};
  constexpr size_t LEAVE_FREE = 120000;
  displayFreePictureCopy();
  boardReplayMakeRoom(900 * 1024);  // this canvas, a second one over it, the pictures beside a list
  for (const int rows : HEIGHTS) {
    const size_t bytes = (size_t)UI_W * rows * 2;
    if (rows < UI_H && rows > 16 && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < bytes + LEAVE_FREE)
      continue;
    uint16_t *canvas = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!canvas)
      continue;
    for (CanvasInfo &c : canvases) {
      if (!c.base) {
        c = {canvas, rows};
        if (rows < UI_H)
          Serial.printf("[ui] no room for a whole canvas: the menu is drawn in strips of %d rows (PSRAM free %u, largest block %u)\n", rows,
                        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return canvas;
      }
    }
    free(canvas);  // (more canvases at once than this knows of)
    return nullptr;
  }
  return nullptr;
}

void uiCanvasFree(uint16_t *canvas) {
  for (CanvasInfo &c : canvases) {
    if (c.base && c.base == canvas)
      c = {nullptr, 0};
  }
  target = nullptr;
  drawAgain = nullptr;  // (what it draws with may be gone with the screen)
  bandTop = 0;
  bandBottom = UI_H;
  applyClip();
  free(canvas);
}

bool uiStrips() {
  if (forcedRows)
    return true;
  for (const CanvasInfo &c : canvases) {
    if (c.base && c.rows < UI_H)
      return true;
  }
  return false;
}

bool uiCanvasWhole(const uint16_t *canvas) {
  return stripRows(canvas) >= UI_H;
}

void uiForceStrips(int rows) {
  forcedRows = rows > 0 ? max(16, rows & ~7) : 0;
}

void uiSetTarget(uint16_t *canvas) {
  target = canvas;
  const int rows = stripRows(canvas);
  if (rows && !replaying) {  // a canvas itself, not a strip's moved pointer: its first rows
    bandTop = 0;
    bandBottom = min(rows, UI_H);
    applyClip();
  }
}

UiDrawScope::UiDrawScope(std::function<void(uint16_t *)> again) {
  if (drawDepth++ == 0 && !replaying)
    drawAgain = std::move(again);
}
UiDrawScope::~UiDrawScope() {
  drawDepth--;
}

// Rows [y0, y0 + h), on the 2.16 only the columns from x0 on, w wide. There they go out at the pace of the panel's refresh (display.h); a
// screen drawn in strips does not at each of them.
static void pushRows(const uint16_t *canvas, int y0, int h, int x0 = 0, int w = UI_W) {
#ifdef PANEL_BY_COLUMNS
  displayPush(canvas + (ptrdiff_t)y0 * UI_W + x0, UI_W, x0, y0, w, h, replaying);
#else
  for (int y = y0; y < y0 + h; y += ROWS_PER_PUSH) {
    const int rows = min(ROWS_PER_PUSH, y0 + h - y);
    memcpy(displayBand, canvas + (size_t)y * UI_W, (size_t)rows * UI_W * 2);
    gfx->draw16bitRGBBitmap(0, y, displayBand, UI_W, rows);
  }
#endif
}

// Rows [y0, y0+h) strip by strip: the screen drawn again into each, then `each` (the push, or the dump).
template <class Each>
static void eachStrip(uint16_t *canvas, int rows, int y0, int h, Each each) {
  const int userTopBefore = userTop, userBottomBefore = userBottom;
  replaying = true;
  for (int top = y0; top < y0 + h; top += rows) {
    const int n = min(rows, y0 + h - top);
    bandTop = top;
    bandBottom = top + n;
    applyClip();
    uint16_t *moved = canvas - (ptrdiff_t)top * UI_W;  // so that `moved + y * UI_W` is the strip's row y
    if (drawAgain)
      drawAgain(moved);
    each(moved, top, n);
  }
  replaying = false;
  userTop = userTopBefore;
  userBottom = userBottomBefore;
  bandTop = 0;
  bandBottom = min(rows, UI_H);
  applyClip();
  target = canvas;
}

static void push(const uint16_t *canvas, int y0, int h, int x0, int w) {
  if (replaying)
    return;  // a drawing function that pushes by itself, being run again for a strip: the strip is pushed by who runs it
  placeRows(y0, h);
  const int rows = stripRows(canvas);
  if (!rows || rows >= UI_H) {
    pushRows(canvas, y0, h, x0, w);
    return;
  }
  eachStrip((uint16_t *)canvas, rows, y0, h, [=](const uint16_t *moved, int top, int n) { pushRows(moved, top, n, x0, w); });
}

void uiPush(const uint16_t *canvas, int y0, int h) {
  push(canvas, y0, h, 0, UI_W);
}

void uiPushSheet(const uint16_t *canvas, int y0, int h, int x0, int x1) {
  push(canvas, y0, h, x0, x1 - x0);
}

void uiRedrawRows(int y0, int y1) {
  if (!target || !drawAgain || replaying)
    return;
  uiClipRows(y0, y1);
  const int rows = stripRows(target);
  if (rows && rows < UI_H) {
    uiPush(target, y0, y1 - y0);  // strips: each is drawn again on its way out
  } else {
    replaying = true;  // the screen's own pushes and draw scopes stay out of it
    drawAgain(target);
    replaying = false;
    int top = y0, h = y1 - y0;
    placeRows(top, h);
    pushRows(target, top, h);
  }
  uiClipRows(0, UI_H);
}

// The screen shown, onto the panel again (ui.h): a whole canvas holds the picture as it was pushed, a strip has the screen drawn again
// into it.
bool uiShowAgain() {
  if (!target || replaying)
    return false;
  const int rows = stripRows(target);
  if (!rows)
    return false;  // not a menu canvas
  if (rows >= UI_H) {
    pushRows(target, 0, UI_H);
    return true;
  }
  if (!drawAgain)
    return false;
  uiRedrawRows(0, UI_H);
  return true;
}

// The C key's hold box (board_menu.h): its corner drawn again on the whole canvas and pushed; in strips, the screen drawn again
// into each strip (menuLookHints draws the box with it).
void menuHoldRedraw() {
  if (!target || replaying)
    return;
  const int rows = stripRows(target);
  if (!rows)
    return;  // not a menu canvas
  if (rows >= UI_H) {
    if (menuLookCKeyRedraw()) {
      int top = MENU_HOLD_ROWS_TOP, h = MENU_HOLD_ROWS_BOTTOM - MENU_HOLD_ROWS_TOP;
      placeRows(top, h);
      pushRows(target, top, h);
    }
  } else if (menuCKeyOnSheet) {
    uiRedrawRows(MENU_HOLD_ROWS_TOP, MENU_HOLD_ROWS_BOTTOM);
  }
}

static bool dumpTaken;  // the PC still reads
static void dumpBytes(const uint8_t *q, size_t bytes) {
  dumpTaken = dumpTaken && boardSerialSend(q, bytes);
}

void uiDumpCanvas(const uint16_t *canvas) {
  Serial.print("[ui]#");
  dumpTaken = true;
  const int rows = stripRows(canvas);
  if (!rows || rows >= UI_H) {
    dumpBytes((const uint8_t *)canvas, (size_t)UI_W * UI_H * 2);
    return;
  }
  const int userTopBefore = userTop, userBottomBefore = userBottom;
  userTop = 0;  // the whole screen, whatever rows the last key press drew
  userBottom = UI_H;
  eachStrip((uint16_t *)canvas, rows, 0, UI_H, [](const uint16_t *moved, int top, int n) {
    dumpBytes((const uint8_t *)(moved + (size_t)top * UI_W), (size_t)n * UI_W * 2);
  });
  userTop = userTopBefore;
  userBottom = userBottomBefore;
  applyClip();
}

uint16_t uiBlend(uint16_t a, uint16_t b, int t) {
  const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ar * (16 - t) + br * t) >> 4) << 11) | (((ag * (16 - t) + bg * t) >> 4) << 5) |
                    ((ab * (16 - t) + bb * t) >> 4));
}

#ifdef TAMA_BOARD_LCD154
void uiClipCanvasRows(int y0, int y1) {
  userTop = max(0, y0);
  userBottom = min(UI_H, y1);
  applyClip();
}
#endif

void uiClipRows(int y0, int y1) {
#ifdef TAMA_BOARD_LCD154
  y0 = place(y0);
  y1 = place(y1);
#endif
  userTop = max(0, y0);
  userBottom = min(UI_H, y1);
  applyClip();
}
int uiClipTop() {
  return clipTop;
}
int uiClipBottom() {
  return clipBottom;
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

#ifdef TAMA_BOARD_LCD154
void uiFillCanvasRect(int x, int y, int w, int h, uint16_t colour) {
  for (int j = max(y, clipTop); j < min(y + h, clipBottom); j++) {
    for (int i = max(x, clipLeft); i < min(x + w, clipRight); i++)
      target[j * UI_W + i] = colour;
  }
}

void uiPicture(int x, int y, int w, int h, const std::function<uint16_t(int, int)> &pixel) {
  int x0 = x, y0 = y, wide = w, high = h;
  placeRect(x0, y0, wide, high);
  for (int j = max(0, clipTop - y0); j < min(high, clipBottom - y0); j++) {
    uint16_t *row = target + (y0 + j) * UI_W;
    for (int i = max(0, clipLeft - x0); i < min(wide, clipRight - x0); i++)
      row[x0 + i] = pixel(i * w / wide, j * h / high);
  }
}
#endif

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

void uiFillRect(int x, int y, int w, int h, uint16_t colour) {
  placeRect(x, y, w, h);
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
// was most of a menu redraw (23 ms for the game list's picture frame alone). The four corners are mirror images of each other.
constexpr int CORNER_TABLE_MAX_RADIUS = 40;
static const uint8_t *cornerTable(int radius) {
  static uint8_t *tables[CORNER_TABLE_MAX_RADIUS + 1];
  if (!tables[radius]) {
    uint8_t *t = (uint8_t *)malloc((size_t)radius * radius);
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
  placeRound(x, y, w, h, radius);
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
  placeRound(x, y, w, h, radius);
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

// A tick box: the outline, and the tick in it when it is on.
void uiTickBox(int x, int y, int size, bool ticked, uint16_t colour) {
  uiStrokeRound(x, y, size, size, 5, 2, colour);
  if (!ticked)
    return;
  int w = size, h = size, radius = 5;
  placeRound(x, y, w, h, radius);
  const float ax = w * 0.24f, ay = h * 0.52f, bx = w * 0.43f, by = h * 0.71f, cx = w * 0.77f, cy = h * 0.30f, thick = w * 0.065f;
  auto from = [](float px, float py, float x0, float y0, float x1, float y1) {  // how far a point is from a line's nearest part
    const float dx = x1 - x0, dy = y1 - y0;
    const float t = constrain(((px - x0) * dx + (py - y0) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return hypotf(px - x0 - t * dx, py - y0 - t * dy);
  };
  for (int j = max(0, clipTop - y); j < min(h, clipBottom - y); j++) {
    for (int i = 0; i < w; i++) {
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

static int textWidth(const UiFont &f, const char *s) {
  int w = 0;
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g)
      w += g->adv * FONT_PX;
  }
  return w;
}

#ifdef TAMA_BOARD_LCD154
// Each of the glyph's pixels as a block of 2 x 2 that starts on an even column and row: one whole LCD pixel.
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
#else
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

#endif

#ifdef TAMA_BOARD_LCD154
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
void uiText(UiFontId id, int x, int y, const char *s, uint16_t colour) {
  const UiFont &f = fontOf(id);
  while (*s) {
    const UiGlyph *g = glyphOrSubstitute(f, nextCodePoint(&s));
    if (g) {
      drawGlyph(f, g, x, y, colour);
      x += g->adv * FONT_PX;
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

// ---- text outside the menus ---------------------------------------------------------------------------------------------------------

// The loading screen's words (TamaBoard's board_loading.h) in the menus' own font: drawn into a band of the panel's width and sent.
// The band is this function's own, in the place of a canvas: `target` points where the band's first row would be row
// BOARD_LOADING_WORDS_TOP of a whole one, and the drawing is kept to its rows.
bool boardLoadingDrawWords(const char *text) {
  constexpr int TOP = BOARD_LOADING_WORDS_TOP, ROWS = BOARD_LOADING_WORDS_H;
  if (!displayBand)
    return false;
  uint16_t *band = (uint16_t *)heap_caps_calloc((size_t)UI_W * ROWS, 2, MALLOC_CAP_SPIRAM);
  if (!band)
    return false;
  uint16_t *const targetBefore = target;
  const int userTopBefore = userTop, userBottomBefore = userBottom, bandTopBefore = bandTop, bandBottomBefore = bandBottom;
  target = band - (ptrdiff_t)TOP * UI_W;
#ifdef TAMA_BOARD_LCD154
  enlarged = false;
#endif
  bandTop = 0;
  bandBottom = UI_H;
  uiClipRows(TOP, TOP + ROWS);
  char cut[48];
  menuLookFit(UI_FONT_BODY, text, BOARD_LOADING_BAR_W, cut, sizeof cut);
  uiText(UI_FONT_BODY, BOARD_LOADING_X, BOARD_LOADING_BASELINE, cut, MENU_TEXT);
  pushRows(target, TOP, ROWS);
#ifdef TAMA_BOARD_LCD154
  enlarged = true;
#endif
  target = targetBefore;
  userTop = userTopBefore;
  userBottom = userBottomBefore;
  bandTop = bandTopBefore;
  bandBottom = bandBottomBefore;
  applyClip();
  free(band);
  return true;
}

// A notice (ui.h): the menus' pieces on a black panel.
static void drawNotice(uint16_t *canvas, const char *title, const char *head, const char *line1, const char *line2, const char *bWord,
                       bool danger) {
  UiDrawScope again([=](uint16_t *c) { drawNotice(c, title, head, line1, line2, bWord, danger); });
  uiSetTarget(canvas);
  if (uiClipBottom() > uiClipTop())
    memset(canvas + (size_t)uiClipTop() * UI_W, 0, (size_t)(uiClipBottom() - uiClipTop()) * UI_W * 2);
  constexpr int ROOM = MENU_RIGHT - MENU_LEFT;
  char cut[96];
  menuLookFit(UI_FONT_HEAD, title, ROOM, cut, sizeof cut);
  uiText(UI_FONT_HEAD, MENU_LEFT, MENU_TITLE_Y, cut, danger ? MENU_DANGER : MENU_TEXT);
  int linesY = MENU_LOADING_LINE_Y;  // under the white lines, or in their place
  for (const char *at = head; at && at[0]; linesY += 36) {
    const char *end = strchr(at, '\n');
    char line[96];
    snprintf(line, sizeof line, "%.*s", end ? (int)(end - at) : (int)strlen(at), at);
    menuLookFit(UI_FONT_BODY, line, ROOM, cut, sizeof cut);
    uiText(UI_FONT_BODY, MENU_LEFT, linesY, cut, MENU_TEXT);
    at = end ? end + 1 : nullptr;
  }
  const char *const lines[2] = {line1, line2};
  for (int i = 0; i < 2; i++) {
    if (lines[i] && lines[i][0]) {
      menuLookFit(UI_FONT_SMALL, lines[i], ROOM, cut, sizeof cut);
      uiText(UI_FONT_SMALL, MENU_LEFT, linesY + i * 24, cut, MENU_QUIET);
    }
  }
  if (bWord && bWord[0])
    uiTextCentered(UI_FONT_SMALL, MENU_KEY_B_X, MENU_HINT_Y, bWord, MENU_QUIET);
}

bool uiNotice(const char *title, const char *head, const char *line1, const char *line2, const char *bWord, bool danger) {
  if (!displayBand)
    return false;
  uint16_t *canvas = uiCanvasAlloc();
  if (!canvas)
    return false;
  drawNotice(canvas, title, head, line1, line2, bWord, danger);
  uiPush(canvas, 0, UI_H);
  uiCanvasFree(canvas);
  return true;
}
