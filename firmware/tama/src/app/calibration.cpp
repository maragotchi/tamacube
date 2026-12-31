#include "calibration.h"

#include "buttons.h"
#include "display.h"
#include "game.h"
#include "ui.h"
#include <board_menu_look.h>

constexpr int POINTS[4][2] = {{60, 60}, {420, 60}, {420, 420}, {60, 420}};
constexpr float MAX_FIT_ERROR_PX = 30;  // a bigger error means a mis-tap: start again
constexpr int SAMPLES_PER_POINT = 30;
static bool calibrationFirstRun = false;  // the first-run setup's step: the crosses say where to do it again
constexpr uint16_t COLOUR_INK = MENU_ON_ACCENT;  // the menus' colours (board_menu_look.h)
#define COLOUR_TARGET MENU_ACCENT  // (the Menu colour setting: read when it is drawn)
#define COLOUR_SAVE MENU_ACCENT

static bool cancelled() {
  if (buttonsNow() & KEY_C)
    return true;
  while (Serial.available()) {
    if (Serial.read() == 'x')
      return true;
  }
  return false;
}

static void showTarget(uint16_t *canvas, int x, int y, int step) {
  memset(canvas, 0, (size_t)UI_W * UI_H * 2);
  uiFillRect(x - 26, y - 2, 52, 4, UI_WHITE);
  uiFillRect(x - 2, y - 26, 4, 52, UI_WHITE);
  uiStrokeRound(x - 16, y - 16, 32, 32, 16, 3, COLOUR_TARGET);
  // the menus' text (board_menu_look.h), without a title: the crosses take the corners
  char count[24];
  snprintf(count, sizeof count, "Cross %d of 4", step);
  menuLookEmpty("Tap the centre of the cross", "Hold your finger there for a moment.", count);
  if (calibrationFirstRun)
    menuLookHelp("This can be changed later in Settings.", "C cancels.");
  else
    menuLookHelp("C cancels.");
  uiPush(canvas, 0, UI_H);
}

// Waits for a press, averages the position while it is held, waits for the release. False if cancelled.
static bool tapRaw(int *x, int *y) {
  int rx, ry;
  while (!touchReadRaw(&rx, &ry)) {
    if (cancelled())
      return false;
    delay(10);
  }
  delay(60);  // let the finger settle
  long sumX = 0, sumY = 0;
  int n = 0;
  for (int i = 0; i < SAMPLES_PER_POINT; i++) {
    if (touchReadRaw(&rx, &ry)) {
      sumX += rx;
      sumY += ry;
      n++;
    }
    delay(8);
  }
  while (touchReadRaw(&rx, &ry))
    delay(10);
  delay(150);
  if (!n)
    return false;
  *x = sumX / n;
  *y = sumY / n;
  return true;
}

// Dots follow the finger; Save (or B) keeps the calibration, C starts again. Returns true to keep it.
static bool checkScreen(uint16_t *canvas) {
  memset(canvas, 0, (size_t)UI_W * UI_H * 2);
  menuLookTitle("Draw to check");
  menuLookEmpty("Draw with your finger", "The dots should land right under it.");
  menuLookHelp("B or Save keeps it.", "C calibrates again.");
  uiFillRound(140, 400, 200, 56, MENU_BAR_RADIUS, COLOUR_SAVE);
  uiTextCentered(UI_FONT_BODY, 240, 436, "Save", COLOUR_INK);
  uiPush(canvas, 0, UI_H);
  uint8_t previous = buttonsNow();
  const uint32_t shownAt = millis();
  for (;;) {
    int x, y;
    if (touchRead(&x, &y)) {
      if (y >= 400 && x >= 140 && x < 340) {
        if (millis() - shownAt > 600)
          return true;
      } else {
        uiFillRound(x - 6, y - 6, 12, 12, 6, COLOUR_TARGET);
        const int y0 = max(0, (y - 8) & ~1);
        uiPush(canvas, y0, min(16, UI_H - y0));
      }
    }
    const uint8_t keys = buttonsNow(), pressed = keys & (uint8_t)~previous;
    previous = keys;
    if (pressed & KEY_B)
      return true;
    if (pressed & KEY_C)
      return false;
    while (Serial.available()) {
      const int c = Serial.read();
      if (c == 'b')
        return true;
      if (c == 'c')
        return false;
    }
    delay(10);
  }
}

bool calibrationRun(uint16_t *given, bool firstRun) {
  calibrationFirstRun = firstRun;
  uint16_t *canvas = given ? given : uiCanvasAlloc();
  if (!canvas)
    return false;
  if (!uiCanvasWhole(canvas)) {  // it draws where the finger is, straight into the canvas: not made for a strip of it (ui.h)
    Serial.println("[touch] the calibration needs a whole canvas (461 KB of memory in one piece): not run");
    if (!given)
      uiCanvasFree(canvas);
    return false;
  }
  uiSetTarget(canvas);
  touchWake();
  delay(250);
  while (buttonsNow() & KEY_C)
    delay(10);  // the key that opened the menu may still be down

  float original[6];
  touchGetCalibration(original);
  bool saved = false;
  for (bool done = false; !done;) {
    int raw[4][2] = {};
    bool ok = true;
    for (int i = 0; i < 4 && ok; i++) {
      showTarget(canvas, POINTS[i][0], POINTS[i][1], i + 1);
      ok = tapRaw(&raw[i][0], &raw[i][1]);
      Serial.printf("[touch] cal %d: raw %d,%d -> %d,%d\n", i + 1, raw[i][0], raw[i][1], POINTS[i][0], POINTS[i][1]);
    }
    if (!ok)
      break;  // cancelled: keep whatever was there
    float fit[6], worst;
    if (!touchFitCalibration(raw, POINTS, fit, &worst))
      continue;
    Serial.printf("[touch] fit error %.1f px\n", worst);
    if (worst > MAX_FIT_ERROR_PX)
      continue;
    touchUseCalibration(fit);  // so the check screen uses it
    if (checkScreen(canvas)) {
      touchSaveCalibration(fit);
      Serial.println("[touch] calibration saved");
      saved = done = true;
    }
  }
  if (!saved)
    touchUseCalibration(original);
  if (game.configRow != CONFIG_PLUS_COLOR)
    touchSleep();  // only Plus Color's petting keeps the chip awake
  if (!given)
    uiCanvasFree(canvas);
  return saved;
}
