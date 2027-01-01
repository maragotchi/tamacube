// The 48 pixels of the panel round the game's picture, in the Smart's and the Pix's apps: a border from the microSD card and the battery
// icon. The files, the settings and the looks are the Tamagotchi app's (its bezel.cpp and battery_meter.cpp, which keep their own code:
// they are tied to that app's display), so a choice made in one app is the same in the others.
//
// Nothing here draws on the panel. The app's picture task asks for the frame's pixels a row at a time and sends them (board_push.h), and
// a menu changes the settings while that task is off the panel; no two tasks are ever in here at once (but for boardBorderPicture).
#pragma once
#include <Arduino.h>

#include "TamaBoard.h"

constexpr int BOARD_FRAME_W = 48, BOARD_FRAME_PICTURE = 384;  // the frame's width, and the picture's square inside it

// ---- the border --------------------------------------------------------------------------------------------------------------------------
// /borders/<name>.bdr, put on the card by the web app: "TBDR", 480 and 48 as two little-endian 16-bit numbers, then the frame's four strips
// in RGB565: top 480 x 48, bottom 480 x 48, left 48 x 384, right 48 x 384.
constexpr int BOARD_BORDER_NAME = 32, BOARD_BORDER_MAX = 250;  // (40 until 31 December: the owner; the web app's borderLimit knows both)

// Reads the settings and the chosen border's file. `app` ends the names of this app's own settings ("smart", "pix"). Everything here that
// reads the card (this, boardBorderUse, List and Picture) wants it mounted, and called by whoever may read it now (the app's own lock).
void boardFrameBegin(const char *app);
const char *boardBorderName();             // the border in use, "" for none
bool boardBorderUse(const char *name);     // "": none. False: not a file this board can read, and the border stays as it was
int boardBorderPercent();                  // its brightness, 20 to 100
void boardBorderNextPercent();
bool boardBorderShared();                  // one border for every game and app, or this app's own
void boardBorderSetShared(bool shared);
int boardBorderList(char (*names)[BOARD_BORDER_NAME], int max);  // the borders on the card, sorted by name
// One of them small, for a list: the whole panel in BOARD_BORDER_PICTURE pixels square, at the brightness chosen, the game's place dark grey.
// Reads its file only (from any task); false when it is not one. "": no border.
constexpr int BOARD_BORDER_PICTURE = 128;
bool boardBorderPicture(const char *name, uint16_t *out);

// `w` pixels of row y of the panel from column x0 on, the high byte first as the panel wants it: the border, or black. Never the picture's
// own square, nor a row that goes on across it. `darker`: 0 to 16, that far towards black (behind a menu). `white`: 0 to 255, that far towards white.
void boardFrameRow(uint16_t *out, int x0, int y, int w, int darker = 0, int white = 0);

// The frame's flash when a screenshot is taken: white, then back to the border in a few steps, as a camera's (the owner, 30 November).
// boardFlashStart() from any task; boardFlashWhite() is what `white` of boardFrameRow should be now: 0 to 255, or -1 when no flash runs.
void boardFlashStart();
int boardFlashWhite();

// ---- the battery icon --------------------------------------------------------------------------------------------------------------------
// Settings > Battery icon, one choice for every app (NVS "batt_icon"): always on; auto hide: for 2 s when the screen comes on, while the
// board charges, and below 20 %; off: nothing until 5 %, then a red cell that blinks until a charger is plugged in.
constexpr int BOARD_METER_X = 324, BOARD_METER_Y = 8, BOARD_METER_W = 112, BOARD_METER_H = 32;  // clear of the panel's rounded corner
const char *boardMeterModeName();
bool boardMeterAlwaysOn();  // the setting, not whether it is on the screen
void boardMeterNextMode();
// Often, by the one task that talks to the power chip (a second one gets wrong answers now and then): reads the battery every 2 s while
// the screen is `lit`, and works out what the icon should look like. An app that reads the battery itself hands its reading over.
void boardMeterStep(bool lit, const BatteryStatus *known = nullptr);
BatteryStatus boardMeterBattery();  // as last read
// `always` in the two below: also when the setting hides it (the menu's first page, where the level can always be looked up).
uint32_t boardMeterLooks(bool always = false);  // 0: not on the screen; else another number whenever it looks different
// Lays the icon's own pixels over `w` pixels of row y from column x0 on, the high byte first.
void boardMeterOver(uint16_t *row, int x0, int y, int w, bool always = false);
// The same for the panel's column x: `column` is its pixels from the panel's first row on. True when there was something of it.
bool boardMeterOverColumn(uint16_t *column, int x, bool always = false);

// ---- both, to the panel ------------------------------------------------------------------------------------------------------------------
// A rectangle of the frame with the icon over it, through the app's own way to the panel: push(x0, y0, w, h, fill), where
// fill(out, row, rows) writes `rows` rows from the rectangle's row `row` on (board_push.h).
template <class Push>
void boardFramePush(Push push, int x0, int y0, int w, int h, int darker = 0, int white = 0, bool meterAlways = false) {
  push(x0, y0, w, h, [=](uint16_t *out, int row, int rows) {
    for (int y = y0 + row; rows > 0; rows--, y++, out += w) {
      boardFrameRow(out, x0, y, w, darker, white);
      boardMeterOver(out, x0, y, w, meterAlways);
    }
  });
}
// The whole frame: its four strips.
template <class Push>
void boardFramePushAll(Push push, int darker = 0, int white = 0, bool meterAlways = false) {
  constexpr int F = BOARD_FRAME_W, S = BOARD_FRAME_PICTURE;
  boardFramePush(push, 0, 0, F + S + F, F, darker, white, meterAlways);
  boardFramePush(push, 0, F, F, S, darker, white, meterAlways);
  boardFramePush(push, F + S, F, F, S, darker, white, meterAlways);
  boardFramePush(push, 0, F + S, F + S + F, F, darker, white, meterAlways);
}
