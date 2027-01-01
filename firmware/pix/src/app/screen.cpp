#include "screen.h"

#include <Preferences.h>
#include <board_frame.h>
#include <board_panel.h>
#include <board_picture.h>
#include <board_replay.h>

#include "core.h"
#include "input.h"
#include "shake.h"
#include "survey.h"
#include "ui.h"

extern Preferences prefs;  // pix.ino

constexpr int PICTURE_SIZE = PIX_PICTURE_W;
static_assert(PICTURE_SIZE == BOARD_PICTURE_SIDE && SCREEN_BAND_BYTES == BOARD_PICTURE_BAND_BYTES, "board_picture.h draws it");
constexpr int STRIP_H = BOARD_FRAME_W, BOTTOM_STRIP_Y = BOARD_FRAME_W + BOARD_FRAME_PICTURE;  // the frame above and below the picture
constexpr int32_t PANEL_BUS_HZ = 80000000;
constexpr uint8_t BOOT_BRIGHTNESS = 160;
constexpr int64_t FRAME_US = 26000;  // the toy has 75 frames a second and its game draws on every second one: 38 passes a second here
constexpr int64_t INPUT_POLL_US = 10000, DRAWING_POLL_US = 3000;  // while a picture goes out the keys are looked at more often: it was always so
constexpr uint16_t COLOUR_PILL = uiRgb(44, 40, 70), COLOUR_PILL_LIT = uiRgb(110, 84, 214), COLOUR_TEXT_DIM = uiRgb(150, 146, 180);
constexpr const char *STRETCH_KEY = "stretch";
constexpr const char *NO_SHUTTER_KEY = "pxnoshut", *NO_KEYS_KEY = "pxnoabc";  // true: hidden
static volatile bool shutterShown = true, keysShown = true;

#ifdef TAMA_BOARD_LCD154
BoardPanel *gfx = new BoardPanel();  // the 1.54's LCD: it halves what is drawn, and needs no device of its own for the bands
#else
// Shared: the bands go out through their own device on the same bus (as in the Smart app).
static Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3, true);
BoardPanel *gfx = new BoardPanel(bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 0, 0, 0, 0);  // keeps the loading screen through a switch
#endif

static uint16_t *band;       // DMA band buffer (internal RAM)
static uint16_t *picture;    // the picture being drawn (PSRAM)
static BoardTurnedPicture onPanel;  // the one the panel shows (PSRAM)
static uint16_t *presented;  // the newest picture from the emulation (PSRAM), under pictureMutex
static uint16_t *strip;      // a strip of the frame being drawn, 480 x 48 (PSRAM)
static SemaphoreHandle_t pictureMutex;
static volatile bool newPicture = false, menuOpen = false, toyOff = false;
static volatile bool parked = false;  // the renderer is off the panel, for the menu; it says so and looks at menuOpen in one go (panelLock)
static portMUX_TYPE panelLock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool stretched = false;
static spi_device_handle_t bandDevice = NULL;
static TaskHandle_t rendererHandle = NULL;

bool screenBegin() {
  pictureMutex = xSemaphoreCreateMutex();
  const bool keep = boardLoadingSurvivedRestart();  // a switch's loading screen is on the panel: it stays (no reset, no clearing)
  if (!gfx->begin(PANEL_BUS_HZ))
    Serial.println("[pix] gfx begin failed");
  boardPanelReleasePins();
  screenApplyDirection();
  if (!keep) {
    gfx->setBrightness(BOOT_BRIGHTNESS);
    gfx->fillScreen(RGB565_BLACK);
  }
#ifndef TAMA_BOARD_LCD154
  spi_device_interface_config_t device = {};
  device.command_bits = 8;
  device.address_bits = 24;
  device.clock_speed_hz = PANEL_BUS_HZ;
  device.spics_io_num = -1;  // the library drives the chip select by hand: so do we
  device.flags = SPI_DEVICE_HALFDUPLEX;
  device.queue_size = 1;
  device.pre_cb = boardRestBefore;  // a rest before every line: board_rest.h
  if (spi_bus_add_device(ESP32QSPI_SPI_HOST, &device, &bandDevice) != ESP_OK)
    Serial.println("[pix] no SPI device for the picture");
#endif
  band = (uint16_t *)heap_caps_malloc(SCREEN_BAND_BYTES, MALLOC_CAP_DMA);
  picture = (uint16_t *)heap_caps_calloc(PICTURE_SIZE * PICTURE_SIZE, 2, MALLOC_CAP_SPIRAM);
  presented = (uint16_t *)heap_caps_calloc(PICTURE_SIZE * PICTURE_SIZE, 2, MALLOC_CAP_SPIRAM);
  strip = (uint16_t *)heap_caps_malloc((size_t)UI_W * STRIP_H * 2, MALLOC_CAP_SPIRAM);
  return band && picture && presented && strip && onPanel.begin(PICTURE_SIZE);
}

void screenApplyDirection() {
  gfx->applyDirection();
}

void screenMessage(const char *text, int y) {
  gfx->setTextSize(2);  // even: every pixel of a character is a 2 x 2 window at even coordinates
  gfx->setTextColor(0xFFFF);
  gfx->setCursor(24, y & ~1);
  gfx->print(text);
}

void screenPresent(const uint16_t *p) {
  xSemaphoreTake(pictureMutex, portMAX_DELAY);
  memcpy(presented, p, PICTURE_SIZE * PICTURE_SIZE * 2);
  newPicture = true;
  xSemaphoreGive(pictureMutex);
}

static volatile uint32_t picturesDrawn = 0, drawUsSum = 0, drawUsMax = 0;
static volatile uint32_t picturesSent = 0, behindSum = 0, behindMax = 0;

ScreenDrawStats screenTakeDrawStats() {
  const ScreenDrawStats s = {picturesDrawn, drawUsSum, drawUsMax, picturesSent, behindSum, behindMax};
  picturesDrawn = drawUsSum = drawUsMax = picturesSent = behindSum = behindMax = 0;  // a few counts may be lost to the renderer meanwhile: these are statistics
  return s;
}

// A picture is wanted only when the display task will draw it at its next pass: not while the last one waits, the menu has the panel or
// the toy is off, and not earlier than one toy frame before that pass (a picture made sooner would only be older when it is drawn).
constexpr int64_t PICTURE_LEAD_US = 17000;
static volatile int64_t nextDrawUs = 0;

bool screenWantsPicture() {
  return !newPicture && !menuOpen && !toyOff && esp_timer_get_time() >= nextDrawUs - PICTURE_LEAD_US;
}

void screenSetToyOff(bool off) {
  toyOff = off;
}
bool screenToyOff() {
  return toyOff;
}

void screenSetMenuOpen(bool open) {
  portENTER_CRITICAL(&panelLock);
  menuOpen = open;
  portEXIT_CRITICAL(&panelLock);
  while (open && rendererHandle && !parked) {
    screenPollNow();  // not at the end of its rest
    vTaskDelay(1);
  }
}
// The renderer, between two pictures: is the panel the menu's now?
static bool parkForMenu() {
  portENTER_CRITICAL(&panelLock);
  parked = menuOpen;
  const bool park = parked;
  portEXIT_CRITICAL(&panelLock);
  return park;
}
bool screenMenuOpen() {
  return menuOpen;
}
const uint16_t *screenPicture() {
  return picture;
}
bool screenStretched() {
  return stretched;
}
void screenSetStretched(bool on) {
  stretched = on;
  prefs.putBool(STRETCH_KEY, on);
}
uint16_t *screenBand() {
  return band;
}
spi_device_handle_t screenBandDevice() {
  return bandDevice;
}
void screenPush(const uint16_t *pixels, int stride, int x0, int y0, int w, int h) {
  boardPushCanvas(gfx, bandDevice, band, SCREEN_BAND_BYTES, pixels, stride, x0, y0, w, h);
}

// ---- the colour dots -------------------------------------------------------------------------------------------------------------------
static volatile bool dotsOn = false;
static bool dotsDrawn = false;  // the panel shows them

void screenSetColourDots(bool on) {
  dotsOn = on;
}
bool screenColourDots() {
  return dotsOn;
}
// All that is above the bar, beside it and up to DOT_BELOW under it is the nearest dot's: a finger covers the bar and comes down next to it, and
// there it was a press of A, B or C, and C leaves the camera (the owner's video of 30 December). On the 1.54 this is 5 mm.
constexpr int DOT_BELOW = 85;
int screenDotAt(int x, int y) {
  if (y > DOT_Y + DOT_BAR_RADIUS + DOT_BELOW)
    return -1;
  return constrain((x - screenDotX(0) + DOT_PITCH / 2) / DOT_PITCH, 0, DOT_COUNT - 1);
}

// Column x of a disc drawn wide: from the one whose middle is at panel column `from` to the one at `to`. `column` begins at the panel's row y0.
static void discColumn(uint16_t *column, int x, int y0, int from, int to, int radius, uint16_t colour) {
  const int dx = x < from ? from - x : x > to ? x - to : 0;
  if (dx > radius)
    return;
  const int half = (int)sqrtf((float)(radius * radius - dx * dx));
  for (int y = DOT_Y - half; y <= DOT_Y + half; y++)
    column[y - y0] = boardHighFirst(colour);
}
// Their part of the panel's column x, from row y0 on. They lie on a bar of their own: on the bare picture the white one was lost on a white
// view, and the black one on a black view (the owner, 24 December). Bar and dots have a white line and a dark one round them, so that
// one of the two shows on whatever is behind.
constexpr int DOTS_FROM = screenDotX(0) - DOT_BAR_RADIUS, DOTS_TO = screenDotX(DOT_COUNT - 1) + DOT_BAR_RADIUS + 1;  // the bar's columns
static void dotsOver(uint16_t *column, int x, int y0) {
  static const uint16_t COLOURS[DOT_COUNT] = {uiRgb(237, 28, 36), uiRgb(255, 242, 0), uiRgb(63, 72, 204), uiRgb(255, 255, 255), uiRgb(0, 0, 0)};
  constexpr uint16_t DARK = uiRgb(20, 20, 26), WHITE = uiRgb(255, 255, 255), BAR = uiRgb(72, 66, 110);
  const int first = screenDotX(0), last = screenDotX(DOT_COUNT - 1);
  discColumn(column, x, y0, first, last, DOT_BAR_RADIUS, WHITE);
  discColumn(column, x, y0, first, last, DOT_BAR_RADIUS - 2, DARK);
  discColumn(column, x, y0, first, last, DOT_BAR_RADIUS - 4, BAR);
  for (int i = 0; i < DOT_COUNT; i++) {
    const int middle = screenDotX(i);
    discColumn(column, x, y0, middle, middle, DOT_RADIUS, DARK);
    discColumn(column, x, y0, middle, middle, DOT_RADIUS - 1, WHITE);
    discColumn(column, x, y0, middle, middle, DOT_RADIUS - 4, COLOURS[i]);
  }
}

// ---- the picture -----------------------------------------------------------------------------------------------------------------------
constexpr auto toPanel = [](int x0, int y0, int w, int h, auto fill, int step = 1) { screenFill(x0, y0, w, h, fill, step); };

static bool overPicture(uint16_t *column, int x, int y0) {
  const bool dots = dotsDrawn && x >= DOTS_FROM && x < DOTS_TO;
  if (dots)
    dotsOver(column, x, y0);
  return (stretched && boardMeterOverColumn(column, x)) || dots;  // stretched, the battery icon lies on the picture
}

// Only what changed goes to the panel, and the bands in `also`.
static void drawPicture(bool all, uint32_t also) {
  const uint32_t changed = onPanel.take(picture, PICTURE_SIZE, 0, PICTURE_SIZE);
  boardReplayPicture(onPanel.view().pixels, onPanel.view().across, true, changed);
  uint32_t bands = changed | (all ? BOARD_PICTURE_ALL : also);
  if (dotsDrawn != dotsOn)
    bands |= boardPictureBandsAt(DOTS_FROM, DOTS_TO, stretched);
  dotsDrawn = dotsOn;
  if (!bands)
    return;
  static int64_t polledAt = 0;
  const uint32_t behind = boardPictureColumns<PICTURE_SIZE>(gfx, bandDevice, band, SCREEN_BAND_BYTES, onPanel.view(), bands, stretched, overPicture, [] {
    const int64_t now = esp_timer_get_time();
    if (now - polledAt < DRAWING_POLL_US)
      return;
    polledAt = now;
    inputPoll();
  }, boardHighFirst, dotsDrawn ? DOT_Y + DOT_BAR_RADIUS + 1 : BOARD_METER_Y + BOARD_METER_H);
  picturesSent = picturesSent + 1;
  behindSum = behindSum + behind;
  if (behind > behindMax)
    behindMax = behind;
}

// ---- the frame round it ------------------------------------------------------------------------------------------------------------------
static void pill(int centreX, int y, int w, const char *label, bool lit, bool bright) {
  uiFillRound(centreX - w / 2, y, w, 30, 12, lit ? COLOUR_PILL_LIT : COLOUR_PILL);
  uiTextCentered(UI_FONT_SMALL, centreX, y + 22, label, lit || bright ? UI_WHITE : COLOUR_TEXT_DIM);
}

constexpr int PHOTO_BUTTON_W = 128;

bool screenPhotoButtonAt(int x, int y) {
  return y < DOT_Y - DOT_BAR_RADIUS - 3 && abs(x - LCD_WIDTH / 2) < PHOTO_BUTTON_W / 2 + 16;
}

// The toy draws it at (3, 112) to (19, 126) of its 128 x 128. A finger's width more to the right and above; over the letter A it is A.
bool screenCameraIconAt(int x, int y) {
  const int side = stretched ? LCD_WIDTH : BOARD_FRAME_PICTURE, edge = (LCD_WIDTH - side) / 2;
  return x < edge + 27 * side / PICTURE_SIZE && y >= edge + 104 * side / PICTURE_SIZE && y < edge + side;
}

// The strip above the picture, or the one below: the border (or black), and on it at the top the "Photo" button unless it is hidden, and
// at the bottom A, B and C, each under the third of the panel that is its touch zone, with what B and C do while the toy's camera is on.
// The battery icon over it.
static void drawStrip(bool bottom, unsigned mask, const PhotoKeys &photo, int white) {
  const int y0 = bottom ? BOTTOM_STRIP_Y : 0;
  uiSetTarget(strip, STRIP_H);
  for (int y = 0; y < STRIP_H; y++) {
    uint16_t *const row = strip + (size_t)y * UI_W;
    boardFrameRow(row, 0, y0 + y, UI_W, 0, white);
    boardSwapPixels(row, row, UI_W);  // the drawing kit's order
  }
  if (bottom && keysShown) {
    const char *const labels[3] = {"A", photo.onB ? "B Photo" : "B", photo.backOnC ? "C Back" : "C"};
    const bool lit[3] = {(mask & PIX_KEY_A) != 0, (mask & (photo.onB ? PIX_KEY_SHUTTER : PIX_KEY_B)) != 0, (mask & PIX_KEY_C) != 0};
    for (int i = 0; i < 3; i++)
      pill(LCD_WIDTH / 6 + i * LCD_WIDTH / 3, 6, 96, labels[i], lit[i], labels[i][1]);  // (with a word it is brighter)
  } else if (!bottom && shutterShown) {
    pill(LCD_WIDTH / 2, 12, PHOTO_BUTTON_W, "Photo", (mask & PIX_KEY_SHUTTER) != 0, false);
  }
  screenFill(0, y0, UI_W, STRIP_H, [=](uint16_t *out, int row, int rows) {
    for (; rows > 0; rows--, row++, out += UI_W) {
      boardSwapPixels(out, strip + (size_t)row * UI_W, UI_W);
      boardMeterOver(out, 0, y0 + row, UI_W);
    }
  });
}

static void drawSides(int white) {
  boardFramePush(toPanel, 0, BOARD_FRAME_W, BOARD_FRAME_W, BOARD_FRAME_PICTURE, 0, white);
  boardFramePush(toPanel, BOARD_FRAME_W + BOARD_FRAME_PICTURE, BOARD_FRAME_W, BOARD_FRAME_W, BOARD_FRAME_PICTURE, 0, white);
}

// ---- the battery -----------------------------------------------------------------------------------------------------------------------
// The cell and USB power, read here every 2 s: this task is the only one that talks to the power chip (it reads key B there many
// times a frame, and a second task reading the chip got wrong answers now and then). "On battery" needs two readings in a row that
// say a cell is fitted, at a believable voltage, and USB power absent: a wrong "on battery" would put the chip to sleep on USB.
constexpr int64_t BATTERY_READ_US = 2000000;
static BatteryStatus batteryNow = {};
static volatile bool batteryOn = false;

static void batteryPoll(int64_t now) {
  static int64_t readUs = 0;
  static bool last = false;
  if (readUs && now - readUs < BATTERY_READ_US)
    return;
  readUs = now ? now : 1;
  const BatteryStatus b = pmuReadBattery();
  const bool on = b.present && !b.vbus && b.millivolts > 2500 && b.millivolts < 5000;
  batteryOn = on && last;
  last = on;
  batteryNow = b;
}

bool screenOnBattery() {
  return batteryOn;
}
BatteryStatus screenBattery() {
  return batteryNow;  // for a status line: a reading torn by the other task would only print oddly
}

// ---- the task ----------------------------------------------------------------------------------------------------------------------------
static volatile int jobWanted = 0;

static void rendererTask(void *) {
  bool current = false;     // the panel shows the picture in onPanel and the frame round it
  bool dark = false;        // the panel is off and the touch chip asleep, while the toy is switched off
  unsigned maskShown = 0;   // the toy's buttons as the strips show them
  PhotoKeys photoShown = {};
  uint32_t meterShown = 0;  // what the battery icon on the panel looks like (boardMeterLooks)
  int whiteShown = -1;      // how white the frame on the panel is (boardFlashWhite)
  for (;;) {
    const int64_t t0 = esp_timer_get_time();
    nextDrawUs = t0 + FRAME_US;
    if (jobWanted) {  // survey.h: the chips' settings, or the power survey (which needs the toy off and the panel dark, and leaves them so)
      if (jobWanted != SURVEY_RUN || (toyOff && dark && !menuOpen))
        surveyJob(jobWanted);
      else
        surveyRefused();
      jobWanted = 0;
      continue;
    }
    if (dark && (menuOpen || !toyOff)) {
      inputTouchOn(true);
      gfx->displayOn();
      dark = false;
    }
    if (!dark && parkForMenu()) {
      current = false;  // the menu draws over everything
      vTaskDelay(1);
      continue;
    }
    inputPoll();
    batteryPoll(t0);
    if (toyOff) {
      if (!dark) {
        gfx->fillScreen(RGB565_BLACK);  // nothing of the last picture is left when it comes on again
        gfx->displayOff();
        inputTouchOn(false);  // the keys wake the toy, the glass does not: the touch chip sleeps until it is on again
        boardMeterStep(false);
        dark = true;
        current = false;
      }
      newPicture = false;  // pictures of a switched-off toy are black anyway
    } else {
      boardMeterStep(true, &batteryNow);
      boardReplayStep(replayWanted());
      bool fresh = false;
      if (newPicture) {
        xSemaphoreTake(pictureMutex, portMAX_DELAY);
        memcpy(picture, presented, PICTURE_SIZE * PICTURE_SIZE * 2);
        newPicture = false;
        xSemaphoreGive(pictureMutex);
        fresh = true;
      }
      const uint32_t meter = boardMeterLooks();
      const bool meterChanged = meter != meterShown;
      if (fresh || !current || dotsDrawn != dotsOn || (meterChanged && stretched)) {
        const int64_t d0 = esp_timer_get_time();
        drawPicture(!current, meterChanged && stretched ? BOARD_PICTURE_METER_BANDS : 0);
        const uint32_t us = (uint32_t)(esp_timer_get_time() - d0);
        picturesDrawn = picturesDrawn + 1;
        drawUsSum = drawUsSum + us;
        if (us > drawUsMax)
          drawUsMax = us;
      }
      const unsigned mask = inputMask() | (inputBackKept() ? PIX_KEY_C : 0u);  // a C that waits for the toy is lit until it has had it
      const PhotoKeys photo = inputPhotoKeys();
      const int white = boardFlashWhite();
      if (!stretched && !menuOpen) {
        const bool all = !current || white != whiteShown || photo != photoShown, pressed = mask != maskShown;
        if (!current || white != whiteShown)
          drawSides(max(white, 0));
        if (all || meterChanged || pressed)
          drawStrip(false, mask, photo, max(white, 0));
        if (all || pressed)
          drawStrip(true, mask, photo, max(white, 0));
      }
      maskShown = mask;
      photoShown = photo;
      meterShown = meter;
      whiteShown = white;
      current = true;
    }
    int64_t left = FRAME_US - (esp_timer_get_time() - t0);
    do {  // input is read through the wait too, and at once when screenPollNow() asks
      ulTaskNotifyTake(pdTRUE, left >= INPUT_POLL_US ? pdMS_TO_TICKS(INPUT_POLL_US / 1000) : 1);
      if (menuOpen)
        break;  // from here on the keys are the menu's to read
      inputPoll();
      left = FRAME_US - (esp_timer_get_time() - t0);
    } while (left > 0);
  }
}

bool screenShutterShown() {
  return shutterShown;
}
bool screenKeysShown() {
  return keysShown;
}
void screenShowShutter(bool on) {
  shutterShown = on;
  prefs.putBool(NO_SHUTTER_KEY, !on);
}
void screenShowKeys(bool on) {
  keysShown = on;
  prefs.putBool(NO_KEYS_KEY, !on);
}

void screenStartTask() {
  shutterShown = !prefs.getBool(NO_SHUTTER_KEY, false);
  keysShown = !prefs.getBool(NO_KEYS_KEY, false);
  stretched = prefs.getBool(STRETCH_KEY, false);
  xTaskCreatePinnedToCore(rendererTask, "gfx", 8192, NULL, 1, &rendererHandle, 0);  // 8 KB since the survey: it wakes the sound chip from here
}

void screenPollNow() {
  if (rendererHandle)
    xTaskNotifyGive(rendererHandle);
}

void screenRunJob(int job) {
  if (!rendererHandle)
    return;
  jobWanted = job;
  screenPollNow();
  while (jobWanted)
    delay(10);
}
