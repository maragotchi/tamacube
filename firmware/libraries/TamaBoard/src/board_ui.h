// The drawing kit of the menus in the Smart's and the Pix's apps: everything is drawn into a 480 x 480 RGB565 canvas in PSRAM and then pushed
// to the panel, all of it or a band of rows. Shapes have anti-aliased edges; the text is the app's ui/ui_fonts.h. Each app's ui.cpp has the
// code (board_ui_code.h), after its own fonts and screen.h. (The Tamagotchi app has a ui.cpp of its own: it draws for three displays.)
#pragma once
#include <Arduino.h>

#include "TamaBoard.h"

constexpr int UI_W = LCD_WIDTH, UI_H = LCD_HEIGHT;

constexpr uint16_t uiRgb(int r, int g, int b) {
  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}
constexpr uint16_t UI_WHITE = uiRgb(255, 255, 255);
constexpr uint16_t UI_DIM = uiRgb(172, 172, 172);  // quiet text: the grey of the menus (board_menu_look.h)

enum UiFontId { UI_FONT_SMALL, UI_FONT_BODY, UI_FONT_HEAD };

// A canvas is only held while a menu is open (PSRAM is almost full while a big ROM runs). Null when PSRAM is full.
uint16_t *uiCanvasAlloc();
void uiCanvasFree(uint16_t *canvas);

// Which canvas the drawing functions below draw into: rows of UI_W pixels, `height` of them (the Pix draws the strips above and below its
// picture this way). The clip is all of it again.
void uiSetTarget(uint16_t *canvas, int height = UI_H);

// Pushes rows [y0, y0+h) of a canvas to the panel: the columns of the menus' sheet (board_menu_look.h: nothing of a menu is outside them),
// or [x0, x0+w). All even: the panel ignores odd windows.
constexpr int UI_SHEET_X = 48, UI_SHEET_W = 384;
void uiPush(const uint16_t *canvas, int y0, int h, int x0 = UI_SHEET_X, int w = UI_SHEET_W);
// Drawing touches only rows [y0, y1) until uiClipRows(0, UI_H): a menu redraws just the rows a key changed (as the Tamagotchi app's).
void uiClipRows(int y0, int y1);
// Drawing touches only columns [x0, x1) until uiClipCols(0, UI_W): a fill that has got partway across.
void uiClipCols(int x0, int x1);
int uiClipTop();
int uiClipBottom();
#ifdef TAMA_BOARD_LCD154
// The 1.54's menus fill its small screen, as in the Tamagotchi app (its ui.h): everything above and below takes the menus' own positions and
// puts them a quarter larger on the canvas. These take the canvas's rows; uiClipTop and uiClipBottom give its rows too.
void uiClipCanvasRows(int y0, int y1);
bool uiRowsDrawn(int y, int h);  // are any of these rows of the menus among those being drawn?
void uiPicture(int x, int y, int w, int h, const uint16_t *pixels);  // w x h of them, enlarged with the menus
#endif

// Mixes two RGB565 colours: t = 0..16 is the share of b.
uint16_t uiBlend(uint16_t a, uint16_t b, int t);

// Plain filled rectangle.
void uiFillRect(int x, int y, int w, int h, uint16_t colour);

// Rounded rectangle, filled / outlined, with optional opacity alpha (0..16).
void uiFillRound(int x, int y, int w, int h, int radius, uint16_t colour, int alpha = 16);
void uiStrokeRound(int x, int y, int w, int h, int radius, int thickness, uint16_t colour, int alpha = 16);
void uiTickBox(int x, int y, int size, bool ticked, uint16_t colour);  // the outline, and the tick in it when it is on

// Text, UTF-8, drawn with its baseline at y. Characters outside the atlas show as a dot.
void uiText(UiFontId font, int x, int y, const char *text, uint16_t colour);
void uiTextCentered(UiFontId font, int centreX, int y, const char *text, uint16_t colour);
int uiTextWidth(UiFontId font, const char *text);
void uiTextRight(UiFontId font, int rightX, int y, const char *text, uint16_t colour);

// A wait outside a menu in the menus' loading look (the Smart reading a TamaSma card, over the game's black picture): the sheet's rows from
// the title down to the bar (menuLookTitle, menuLookLoading), drawn into a band of their own and sent. `whole` false: the bar alone, whose
// block slides along with elapsedMs. From whichever task owns the panel just then, never while a menu is open. False: no memory for the band.
bool uiWaitShow(const char *title, const char *line, uint32_t elapsedMs, bool whole);
