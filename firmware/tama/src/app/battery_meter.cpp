#include "battery_meter.h"

#include <TamaBoard.h>

#include "bezel.h"
#include "display.h"
#include "romcard.h"
#include "ui.h"

// Where the meter sits: right edge at x = 436, clear of the panel's rounded top-right corner. All values are even:
// the CO5300 ignores odd drawing windows.
constexpr int METER_W = 112;
constexpr int METER_H = 32;
constexpr int METER_X = 324;
constexpr int METER_Y = 8;

// Where the digits and the bolt start, and how thick the black outline is. The 1.54's LCD shows half as many pixels, each the average of
// 2 x 2 of these: there everything stands on even places, or it comes out blurred.
#ifdef TAMA_BOARD_LCD154
constexpr int OUTLINE = 2, TEXT_SHIFT = 0, GLYPH_Y = 8, BOLT_X = 76;
#else
constexpr int OUTLINE = 1, TEXT_SHIFT = 1, GLYPH_Y = 9, BOLT_X = 77;
#endif

constexpr uint32_t READ_INTERVAL_MS = 10000;
constexpr uint32_t AUTO_READ_INTERVAL_MS = 2000;  // auto hide: a charger plugged in shows the icon soon
constexpr uint32_t PRETEND_READ_INTERVAL_MS = 1000;
constexpr uint32_t PRETEND_DURATION_MS = 600000;

constexpr uint16_t WHITE = 0xFFFF;
constexpr uint16_t BLACK = 0x0000;
constexpr uint16_t COLOUR_CHARGING = 0x07FF;
constexpr uint16_t COLOUR_GOOD = 0x07E0;
constexpr uint16_t COLOUR_LOW = 0xFD20;
constexpr uint16_t COLOUR_EMPTY = 0xF800;
constexpr uint16_t COLOUR_BOLT = 0xFFE0;

constexpr int MARK_W = 28;  // the card mark (paintCardMark): left of the meter, as high as it
constexpr int MARK_X = METER_X - MARK_W - 4;
static_assert(MARK_X % 2 == 0 && MARK_W % 2 == 0, "the CO5300 ignores odd drawing windows");

// Where the icon and the card mark are put together, and from there to the panel. The 2.16 needs displayBand for the sending.
static uint16_t *workspace() {
#ifdef PANEL_BY_COLUMNS
  static uint16_t *own = (uint16_t *)heap_caps_malloc(METER_W * METER_H * 2, MALLOC_CAP_SPIRAM);
  return displayBand ? own : nullptr;
#else
  return displayBand;
#endif
}
static void workspaceToPanel(int x, int w) {
#ifdef PANEL_BY_COLUMNS
  displayPush(workspace(), w, x, METER_Y, w, METER_H, true);
#else
  gfx->draw16bitRGBBitmap(x, METER_Y, displayBand, w, METER_H);
#endif
}

static BatteryStatus battery = {false, false, false, -2, 0, -1};
static bool redrawWanted = true;
static bool shown = false;  // is the icon on the panel right now
static bool markShown = false;  // is the card mark
static int pretendValue = -1;
static uint32_t pretendUntilMs = 0;

// ---- the setting ----------------------------------------------------------------------------------------------------------

constexpr const char *ICON_KEY = "batt_icon";
constexpr uint32_t WARN_BLINK_MS = 1000;  // the warning: this long on, this long off
static bool warnBlinkedOff = false;
constexpr uint32_t WAKE_SHOWN_MS = 2000;  // auto hide: the icon after the screen came on
static bool wakeShown = true;  // from the screen going dark (or the start) until it has been lit that long: it is on the first picture
static int iconChosen = -1;  // a BatteryIconMode, -1: not read from the settings yet

BatteryIconMode batteryIconMode() {
  if (iconChosen < 0) {
    iconChosen = prefs.getUChar(ICON_KEY, BATTERY_ICON_AUTO);
    if (iconChosen >= BATTERY_ICON_MODES)
      iconChosen = BATTERY_ICON_AUTO;
  }
  return (BatteryIconMode)iconChosen;
}

const char *batteryIconModeName() {
  const BatteryIconMode mode = batteryIconMode();
  return mode == BATTERY_ICON_ALWAYS ? "Always on" : mode == BATTERY_ICON_AUTO ? "Auto hide" : "Off";
}

// The setting is Off and the battery is nearly flat, with no charger plugged in.
static bool batteryWarning() {
  return batteryIconMode() == BATTERY_ICON_OFF && battery.present && battery.percent >= 0 && battery.percent <= BATTERY_WARN_PERCENT &&
         !battery.charging && !battery.vbus;
}

bool batteryIconWanted() {
  if (batteryWarning())
    return !warnBlinkedOff;
  const BatteryIconMode mode = batteryIconMode();
  if (mode == BATTERY_ICON_AUTO)
    return battery.present && battery.percent >= 0 && (wakeShown || battery.charging || battery.percent < BATTERY_LOW_PERCENT);
  return mode == BATTERY_ICON_ALWAYS;
}

static bool pretending(uint32_t nowMs) {
  return pretendValue >= 0 && (int32_t)(pretendUntilMs - nowMs) > 0;
}

static BatteryStatus readBattery() {
  pmuBatteryScreenLit(panelOn());
  BatteryStatus b = pmuReadBattery();
  if (pretending(millis())) {
    b.present = true;
    b.charging = pretendValue > 100;
    b.percent = (int8_t)(pretendValue > 100 ? pretendValue - 101 : pretendValue);
    b.vbus = b.charging;
  }
  return b;
}

// ---- drawing: 5x7 digits and "%" / "-" at double size, a battery body and a charging bolt ------------------------------

static const uint8_t GLYPHS[12][7] = {
    // 0-9, then '%' and '-'
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13}, {0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00}};
static const uint8_t BOLT[7] = {0x06, 0x0C, 0x18, 0x3E, 0x0C, 0x18, 0x30};

static uint16_t *icon;  // METER_W x METER_H pixels, lives in the display band buffer

static void fillRect(int x0, int y0, int x1, int y1, uint16_t colour) {
  for (int y = max(y0, 0); y < min(y1, METER_H); y++) {
    for (int x = max(x0, 0); x < min(x1, METER_W); x++)
      icon[y * METER_W + x] = colour;
  }
}

// One 2x2-pixel dot per set bit of a glyph row. Pass 0 draws each dot's black outline, pass 1 the dot itself on top.
static void drawBitsPass(const uint8_t *rows, int rowCount, int width, int originX, int originY, uint16_t colour,
                         int pass) {
  for (int r = 0; r < rowCount; r++) {
    for (int c = 0; c < width; c++) {
      if (!(rows[r] & (1 << (width - 1 - c))))
        continue;
      const int x = originX + c * 2, y = originY + r * 2;
      if (pass == 0)
        fillRect(x - OUTLINE, y - OUTLINE, x + 2 + OUTLINE, y + 2 + OUTLINE, BLACK);
      else
        fillRect(x, y, x + 2, y + 2, colour);
    }
  }
}

// White text with a black outline: the outlines of all characters first, then the characters.
static void drawText(const char *text, int rightAlignX) {
  const int n = strlen(text);
  const int originX = rightAlignX - n * 12 + TEXT_SHIFT;
  for (int pass = 0; pass < 2; pass++) {
    for (int k = 0; k < n; k++) {
      const int glyph = text[k] == '%' ? 10 : text[k] == '-' ? 11 : text[k] - '0';
      drawBitsPass(GLYPHS[glyph], 7, 5, originX + k * 12, GLYPH_Y, WHITE, pass);
    }
  }
}

// The card mark, left of the meter: a memory card with a red "!" on it, white with a black outline like the meter. Shown while the
// card the game runs from does not answer, or a save has not reached it (romcard.cpp): until 4 December nothing on the screen said so,
// and the game was lost from that moment at the next restart.
static void composeCardMark(uint16_t *mark, uint16_t (*background)(int x, int y), bool on) {
  for (int r = 0; r < METER_H; r++) {
    for (int c = 0; c < MARK_W; c++)
      mark[r * MARK_W + c] = background(MARK_X + c, METER_Y + r);
  }
  if (!on)
    return;
  const auto rect = [mark](int x0, int y0, int x1, int y1, uint16_t colour) {
    for (int y = y0; y < y1; y++) {
      for (int x = x0; x < x1; x++)
        mark[y * MARK_W + x] = colour;
    }
  };
  rect(3, 3, 25, 29, BLACK);  // outline
  rect(4, 4, 24, 28, WHITE);  // the card
  for (int i = 0; i < 7; i++) {  // its top-left corner cut off: the frame shows there, with a black edge
    for (int x = 3; x < 10 - i; x++)
      mark[(3 + i) * MARK_W + x] = background(MARK_X + x, METER_Y + 3 + i);
    mark[(3 + i) * MARK_W + 10 - i] = BLACK;
  }
  rect(12, 9, 16, 20, COLOUR_EMPTY);   // "!"
  rect(12, 22, 16, 26, COLOUR_EMPTY);
}

static void paintCardMark(bool on) {
  if (!workspace() || (!on && !markShown))
    return;
  uint16_t *mark = workspace();
  composeCardMark(mark, bezelBackground, on);
  workspaceToPanel(MARK_X, MARK_W);
  markShown = on;
}

// The meter's picture over what `icon` holds already: the percentage, the cell and its level, the bolt while charging.
// As a warning the cell itself is red: at 5% its level is too thin a line to be seen.
static void composeMeter(bool warning) {
  const bool known = battery.present && battery.percent >= 0;  // without a gauge reading: "--%" and an empty cell
  char text[8];
  if (known)
    snprintf(text, sizeof text, "%d%%", battery.percent);
  else
    strcpy(text, "--%");
  drawText(text, 58);

  const uint16_t fillColour = battery.charging        ? COLOUR_CHARGING
                              : battery.percent >= 40 ? COLOUR_GOOD
                              : battery.percent >= 20 ? COLOUR_LOW
                                                      : COLOUR_EMPTY;
  fillRect(62 - OUTLINE, 6 - OUTLINE, 102 + OUTLINE, 26 + OUTLINE, BLACK);  // outline round the body and the nub
  fillRect(102 + OUTLINE, 12 - OUTLINE, 108 + OUTLINE, 20 + OUTLINE, BLACK);
  fillRect(62, 6, 102, 26, warning ? COLOUR_EMPTY : WHITE);  // body and nub
  fillRect(102, 12, 108, 20, warning ? COLOUR_EMPTY : WHITE);
  fillRect(66 - OUTLINE, 10 - OUTLINE, 98 + OUTLINE, 22 + OUTLINE, BLACK);  // dark cell
  int fillWidth = known ? 32 * battery.percent / 100 : 0;
  if (known && battery.percent > 0 && fillWidth < 2)
    fillWidth = 2;
  if (OUTLINE == 2)
    fillWidth &= ~1;  // (the 1.54: whole pixels of its LCD)
  fillRect(66, 10, 66 + fillWidth, 22, fillColour);
  if (known && battery.charging) {
    for (int pass = 0; pass < 2; pass++)
      drawBitsPass(BOLT, 7, 7, BOLT_X, GLYPH_Y, COLOUR_BOLT, pass);
  }
}

// Only the meter's own pixels, in the workspace: NOTHING everywhere else.
constexpr uint16_t NOTHING = 0x0821;  // a colour the pictures here never use
static void composeMeterAlone(bool warning) {
  icon = workspace();
  for (int i = 0; i < METER_W * METER_H; i++)
    icon[i] = NOTHING;
  composeMeter(warning);
}

// ---- over a stretched picture (display.h) ----------------------------------------------------------------------------------
// There is no frame to hold the meter: the card mark and the meter are kept here as one picture, and display.cpp lays it over each band
// on its way to the panel, so the game drawing under it never wipes it or makes it blink. Made by the main loop, read by the panel task:
// the two never run at once (displayPushStart).
constexpr int OVER_X = MARK_X, OVER_W = METER_X + METER_W - MARK_X;
static_assert(OVER_X == BATTERY_OVER_X && OVER_W == BATTERY_OVER_W, "as display.cpp has it");
static uint16_t *over;  // OVER_W x METER_H pixels
static bool overShown = false;

static void makeOverPicture() {
  static uint32_t made = 0;  // what `over` shows, one bit of it always set
  const bool wanted = batteryIconWanted(), mark = cardTrouble();
  const uint32_t now = 1 | (wanted ? 2 : 0) | (mark ? 4 : 0) | (batteryWarning() ? 32 : 0) |
                       (wanted ? (battery.present ? 8 : 0) | (battery.charging ? 16 : 0) | ((uint32_t)(uint8_t)battery.percent << 8) : 0);
  markShown = mark;
  if (now == made || !workspace())
    return;
  if (!over && (wanted || mark))
    over = (uint16_t *)heap_caps_malloc((size_t)OVER_W * METER_H * 2, MALLOC_CAP_SPIRAM);
  if (over) {
    for (int i = 0; i < OVER_W * METER_H; i++)
      over[i] = NOTHING;
    if (mark) {
      composeCardMark(workspace(), [](int, int) -> uint16_t { return NOTHING; }, true);
      for (int r = 0; r < METER_H; r++)
        memcpy(over + r * OVER_W, workspace() + r * MARK_W, MARK_W * 2);
    }
    if (wanted) {
      composeMeterAlone(batteryWarning());
      for (int r = 0; r < METER_H; r++)
        memcpy(over + r * OVER_W + METER_X - OVER_X, icon + r * METER_W, METER_W * 2);
    }
  }
  overShown = over && (wanted || mark);
  made = now;
  displayRedrawTop();  // the bands under it, with it or without it
}

static_assert(METER_Y + METER_H <= STRETCH_OVER_ROWS, "displayRedrawTop sends every band the meter is on");
void batteryMeterOverStretched(uint16_t *rows, int y0, int count) {
  if (!overShown)
    return;
  for (int y = max(y0, METER_Y); y < min(y0 + count, METER_Y + METER_H); y++) {
    const uint16_t *in = over + (y - METER_Y) * OVER_W;
    uint16_t *out = rows + (size_t)(y - y0) * LCD_WIDTH + OVER_X;
    for (int x = 0; x < OVER_W; x++) {
      if (in[x] != NOTHING)
        out[x] = in[x];
    }
  }
}

bool batteryMeterOverColumn(uint16_t *column, int x) {
  if (!overShown || x < OVER_X || x >= OVER_X + OVER_W)
    return false;
  bool any = false;
  const uint16_t *in = over + x - OVER_X;
  for (int r = 0; r < METER_H; r++, in += OVER_W) {
    const uint16_t c = *in;
    if (c != NOTHING) {
      column[METER_Y + r] = (uint16_t)(c << 8 | c >> 8);
      any = true;
    }
  }
  return any;
}

static void drawMeter() {
  if (!workspace() || displayStretch())
    return;
  icon = workspace();
  for (int r = 0; r < METER_H; r++) {
    for (int c = 0; c < METER_W; c++)
      icon[r * METER_W + c] = bezelBackground(METER_X + c, METER_Y + r);
  }
  if (batteryIconWanted())  // hidden: the frame alone, which also takes away the icon shown until now
    composeMeter(batteryWarning());
  workspaceToPanel(METER_X, METER_W);
  paintCardMark(cardTrouble());
}

static void clearMeter() {
  if (!workspace() || displayStretch())
    return;
  for (int r = 0; r < METER_H; r++) {
    for (int c = 0; c < METER_W; c++)
      workspace()[r * METER_W + c] = bezelBackground(METER_X + c, METER_Y + r);
  }
  workspaceToPanel(METER_X, METER_W);
  paintCardMark(false);
}

// The frame's own meter in the menu's canvas (ui.h), at the place it has in the frame (the owner, 13 December: one design, the same
// font and the same position as with the border). Only its own pixels are drawn: what the menu has there shows between them.
void batteryMeterDrawInMenu() {
  if (!workspace())
    return;
  composeMeterAlone(false);
  for (int r = 0; r < METER_H; r++) {
    for (int c = 0; c < METER_W; c++) {
      if (icon[r * METER_W + c] != NOTHING)
#ifdef TAMA_BOARD_LCD154  // beside the title, ending where the rows' values end (the menu fills the screen: no frame above it)
        uiFillCanvasRect(340 + c, 24 + r, 1, 1, icon[r * METER_W + c]);
#else
        uiFillRect(METER_X + c, METER_Y + r, 1, 1, icon[r * METER_W + c]);
#endif
    }
  }
}

// ---- public -------------------------------------------------------------------------------------------------------------

void batteryMeterInvalidate() {
  redrawWanted = true;
}

void batteryIconNextMode() {
  iconChosen = (batteryIconMode() + 1) % BATTERY_ICON_MODES;
  prefs.putUChar(ICON_KEY, (uint8_t)iconChosen);
  redrawWanted = true;
  if (displayStretch())  // ready before the menu closes: the picture comes back with the new choice on it
    makeOverPicture();
}

void batteryMeterPaint() {
  if (battery.percent == -2 || !panelOn())  // never read yet (the tick draws it), or a picture taken of a dark screen
    return;
  drawMeter();
}

void batteryMeterTick() {
  static uint32_t lastReadMs = 0;
  static bool wasPretending = false, readForWake = false, cardLooked = false;
  static uint32_t bezelSeen = 0;
  const uint32_t ms = millis();

  static uint32_t litSince = 0;
  static bool litBefore = false;
  if (!panelOn()) {  // the handheld's screen is off: keep the whole panel dark (a lit icon all night costs battery)
    litBefore = false;
    if (!wakeShown) {
      wakeShown = true;
      if (displayStretch())  // ready for the first picture when the screen comes on
        makeOverPicture();
    }
    if (shown) {
      clearMeter();
      shown = false;
      Serial.println("[batt] meter hidden (screen off)");
    }
    redrawWanted = true;
    readForWake = false;
    cardLooked = false;
    return;
  }
  // The card the game runs from (romcard.cpp): is it still there, once each time the screen comes on; while it is not, the slot is
  // looked at every few seconds, so that the mark goes soon after the card is back. Nothing of this runs with the screen dark.
  if (!cardLooked) {
    cardLooked = true;
    cardCheckOnWake();
  } else if (cardTrouble()) {
    cardLook();
  }
  if (displayBand && cardTrouble() != markShown)
    redrawWanted = true;
  // Lit, but its picture is not on the panel yet: the meter would show alone on a black screen for a few frames (it did, in the user's
  // video of 23 November). display.cpp paints it with the rest (batteryMeterPaint); what is done here is the reading, so that the
  // number it paints is not the one from before the screen went off.
  if (!displayPictureLit()) {
    if (!readForWake) {
      readForWake = true;
      lastReadMs = ms;
      battery = readBattery();
      if (displayStretch())
        makeOverPicture();
    }
    redrawWanted = true;
    return;
  }
  const bool pretend = pretending(ms);
  if (pretend != wasPretending) {
    wasPretending = pretend;
    redrawWanted = true;
  }
  if (!litBefore) {
    litBefore = true;
    litSince = ms;
  }
  if (wakeShown && ms - litSince >= WAKE_SHOWN_MS) {
    wakeShown = false;
    redrawWanted = true;
  }
  static uint32_t warnSince = 0;
  if (!batteryWarning())
    warnSince = ms;
  const bool blinkedOff = ((ms - warnSince) / WARN_BLINK_MS) % 2 != 0;
  if (blinkedOff != warnBlinkedOff) {  // (the battery is read again at each step, so a charger plugged in ends it at once)
    warnBlinkedOff = blinkedOff;
    redrawWanted = true;
  }
  if (bezelDraws != bezelSeen) {  // the frame was just painted over the margin
    bezelSeen = bezelDraws;
    redrawWanted = true;
  }
  if (!redrawWanted && ms - lastReadMs < (pretend ? PRETEND_READ_INTERVAL_MS : batteryIconMode() == BATTERY_ICON_AUTO ? AUTO_READ_INTERVAL_MS : READ_INTERVAL_MS))
    return;

  lastReadMs = ms;
  battery = readBattery();
  redrawWanted = false;
  if (displayStretch())
    makeOverPicture();
  else
    drawMeter();  // redrawn at every read: whatever painted over it is put right
  if (!shown)
    Serial.println("[batt] meter shown");
  shown = true;
}

void batteryMeterPretend(int value) {
  pretendValue = value;
  pretendUntilMs = millis() + PRETEND_DURATION_MS;
  redrawWanted = true;
  Serial.printf("[batt] pretend battery %d for 10 min\n", value);
}

void batteryMeterPrintStatus() {
  const BatteryStatus b = pmuReadBattery();
  Serial.printf(
      "[batt] present=%d pct=%d (the chip says %d) mv=%u charging=%d vbus=%d regs: s1=%02x s2=%02x lcd(sleep_out=%d disp_on=%d) shown=%d "
      "pretend=%d icon=%s (%s)\n",
      b.present, b.percent, b.gaugePercent, b.millivolts, b.charging, b.vbus, pmuRead(0x00), pmuRead(0x01), (int)E->lcd.sleep_out,
      (int)E->lcd.disp_on, (int)shown, pretendValue,
      batteryIconModeName(), batteryIconWanted() ? "on the screen" : "hidden");
}
