#include "screen.h"

#include <Preferences.h>
#include <TamaBoard.h>
#include <board_frame.h>
#include <board_panel.h>
#include <board_picture.h>
#include <board_replay.h>
#include <driver/spi_master.h>

#include "../core/smart_if.h"
#include "input.h"
#include "motion.h"
#include "ui.h"

extern Preferences prefs;  // smart.ino

constexpr int PICTURE_SIZE = BOARD_PICTURE_SIDE;
constexpr int LCD_PX = BOARD_FRAME_PICTURE;  // the picture on the panel, and where it starts
constexpr int LCD_X0 = BOARD_FRAME_W, LCD_Y0 = BOARD_FRAME_W;
static_assert(SCREEN_BAND_BYTES == BOARD_PICTURE_BAND_BYTES, "what is sent at a time");
constexpr int32_t PANEL_BUS_HZ = 80000000;
constexpr uint8_t BOOT_BRIGHTNESS = 160;
constexpr int64_t INPUT_POLL_US = 5000;
constexpr uint32_t CAPTURE_TIMEOUT_MS = 300, ASLEEP_POLL_MS = 20;
constexpr size_t INTERNAL_KEPT_FREE = 80 * 1024;  // what the rest of the start-up needs after the screen (the card, the sound, the tasks), and some to spare

#ifdef TAMA_BOARD_LCD154
BoardPanel *gfx = new BoardPanel();  // the 1.54's LCD: it halves what is drawn, and needs no device of its own for the bands
#else
// Shared: the bands go out through their own device on the same bus.
static Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3, true);
BoardPanel *gfx = new BoardPanel(bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 0, 0, 0, 0);  // keeps the loading screen through a switch
#endif

static uint16_t *band;     // DMA band buffer (internal RAM)
static uint16_t *picture;  // the 128 x 128 picture
static uint16_t *volatile captureOut = NULL;
static volatile bool menuOpen = false, skipUnchanged = true, asleep = false, asleepDone = false;
static volatile bool parked = false;  // the renderer is off the panel, for the menu; it says so and looks at menuOpen in one go (panelLock)
static portMUX_TYPE panelLock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool stretched = false;
constexpr const char *STRETCH_KEY = "stretch";
static volatile int64_t frameUs = 0;  // the least time between pictures; 0: one for every step of the game (makePicture waits for it)
static volatile uint32_t renderUs = 0, pictureUs = 0, frames = 0, drawn = 0, behindUs = 0, behindMostUs = 0;
constexpr int64_t SNAP_WAIT_US = 40000;  // longer than a step's 29 ms: past it, draw the live picture ...
constexpr int64_t SNAP_SLOW_WAIT_US = 1000000;  // ... unless the game is running, only slowly (a card download): then wait this long at most
constexpr uint32_t CARD_READ_SHOWN_MS = 700;  // "Reading the card" stays this long after the game's last read
static volatile bool frameSnapshot = true;  // draw from the copy taken when the game has done a step (makePicture)
static volatile uint32_t snapWaitUs = 0, snapMisses = 0;
static TaskHandle_t task = NULL;
static spi_device_handle_t bandDevice = NULL;

// The emulator renders the picture for this task and, for the camera, on the emulation's core: they must not overlap.
static SemaphoreHandle_t renderMutex;
static void renderLock(int take) {
  if (take)
    xSemaphoreTake(renderMutex, portMAX_DELAY);
  else
    xSemaphoreGive(renderMutex);
}

bool screenBegin() {
  renderMutex = xSemaphoreCreateMutex();
  sm_set_render_lock(renderLock);
  const bool keep = boardLoadingSurvivedRestart();  // a switch's loading screen is on the panel: it stays (no reset, no clearing)
  if (!gfx->begin(PANEL_BUS_HZ))
    Serial.println("[smart] gfx begin failed");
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
    Serial.println("[smart] no SPI device for the picture");
#endif
  band = (uint16_t *)heap_caps_malloc(SCREEN_BAND_BYTES, MALLOC_CAP_DMA);
  // In internal RAM where there is room (32 KB): in PSRAM every picture pushes the game's data out of the cache the two cores share.
  constexpr size_t PICTURE_BYTES = PICTURE_SIZE * PICTURE_SIZE * 2;
  if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > PICTURE_BYTES + INTERNAL_KEPT_FREE)
    picture = (uint16_t *)heap_caps_malloc(PICTURE_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!picture)
    picture = (uint16_t *)heap_caps_malloc(PICTURE_BYTES, MALLOC_CAP_SPIRAM);
  if (picture)
    memset(picture, 0, PICTURE_BYTES);
  return band && picture;
}

void screenApplyDirection() {
  gfx->applyDirection();
}

void screenMessage(const char *text) {
  gfx->setTextSize(3);
  gfx->setCursor(20, 200);
  gfx->print(text);
}

// The picture on the panel, not a new one: the renderer owns the picture generator's buffers, so a second caller would corrupt both.
void screenCapturePicture(uint16_t *out) {
  if (task && !parked) {
    captureOut = out;
    const uint32_t t0 = millis();
    while (captureOut && millis() - t0 < CAPTURE_TIMEOUT_MS)
      delay(1);
    if (!captureOut)
      return;
    captureOut = NULL;
  }
  memcpy(out, picture, PICTURE_SIZE * PICTURE_SIZE * 2);  // a menu has the panel, or the game sleeps: the last one
}
void screenSetPace(uint32_t frameMs, bool skipIfUnchanged) {
  frameUs = (int64_t)frameMs * 1000;
  skipUnchanged = skipIfUnchanged;
}
bool screenStretched() {
  return stretched;
}
void screenSetStretched(bool on) {
  stretched = on;
  prefs.putBool(STRETCH_KEY, on);
}
bool screenInPicture(int x, int y) {
  return stretched || (x >= LCD_X0 && x < LCD_X0 + LCD_PX && y >= LCD_Y0 && y < LCD_Y0 + LCD_PX);
}

void screenSetMenuOpen(bool open) {
  portENTER_CRITICAL(&panelLock);
  menuOpen = open;
  portEXIT_CRITICAL(&panelLock);
  while (open && task && !parked && !asleepDone)
    vTaskDelay(1);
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
void screenSetAsleep(bool now) {
  asleep = now;
  if (!now)
    asleepDone = false;
}
bool screenAsleepDone() {
  return asleepDone;
}
ScreenStats screenStats() {
  return {frames, drawn, renderUs, pictureUs, snapWaitUs, snapMisses, behindUs, behindMostUs};
}
void screenSetFrameSnapshot(bool on) {
  frameSnapshot = on;
}
bool screenFrameSnapshot() {
  return frameSnapshot;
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
const uint16_t *screenPicture() {
  return picture;
}
TaskHandle_t screenTask() {
  return task;
}

// The keys and the touch screen: read every few milliseconds, whatever else this task is doing.
static void pollInputWhenDue() {
  static int64_t polledAt = 0;
  const int64_t now = esp_timer_get_time();
  if (now - polledAt < INPUT_POLL_US)
    return;
  polledAt = now;
  inputPoll();
}

constexpr auto toPanel = [](int x0, int y0, int w, int h, auto fill, int step = 1) { screenFill(x0, y0, w, h, fill, step); };

static void drawFrame(int white) {
  boardFramePushAll(toPanel, 0, white);
}
static void drawMeter() {
  boardFramePush(toPanel, BOARD_METER_X, BOARD_METER_Y, BOARD_METER_W, BOARD_METER_H);
}

// Only what changed goes to the panel: a menu's picture mostly stands still.
static BoardPictureBands shown;  // the picture on the panel
static void sendPicture(uint32_t bands) {
  behindUs = boardPictureColumns<PICTURE_SIZE>(
      gfx, bandDevice, band, SCREEN_BAND_BYTES, {picture, 1, PICTURE_SIZE}, bands, stretched,
      [](uint16_t *column, int x, int) { return stretched && boardMeterOverColumn(column, x); },  // stretched, the battery icon lies on the picture
      pollInputWhenDue, boardHighFirst, BOARD_METER_Y + BOARD_METER_H);
  if (behindUs > behindMostUs)
    behindMostUs = behindUs;
}

// The picture as the game has it when it has done a step. Drawn from live memory, it could catch the game half-way through its frame
// update (a sprite written, its palette not yet): black lines that stayed until that part of the picture changed. The copy is taken on the
// game's core as soon as the game waits for its next frame (every 29 ms); input is read while waiting for it. With none in time (the game
// stopped or restarting) or no memory for the copy, the live picture is drawn as before. False: a menu wants the panel, no new picture.
static bool makePicture() {
  snapWaitUs = 0;
  if (frameSnapshot && sm_frame_snap_request()) {
    const int64_t t0 = esp_timer_get_time();
    int64_t deadline = t0 + SNAP_WAIT_US;
    uint64_t cyclesSeen = sm_cycles();
    while (!sm_frame_snap_ready()) {
      if (menuOpen)
        return false;
      const int64_t now = esp_timer_get_time();
      if (now >= deadline) {
        // No step in time. While the game's clock still moves it is only slow (a card download runs at a fraction of real
        // time): the live picture would be one caught mid-update, often black. Keep the one on the panel and wait on.
        const uint64_t cycles = sm_cycles();
        if (cycles == cyclesSeen || now - t0 >= SNAP_SLOW_WAIT_US)
          break;
        cyclesSeen = cycles;
        deadline = now + SNAP_WAIT_US;
      }
      vTaskDelay(1);
      pollInputWhenDue();
    }
    snapWaitUs = (uint32_t)(esp_timer_get_time() - t0);
    if (sm_frame_snap_ready()) {
      sm_picture565_snap(picture);
      return true;
    }
    snapMisses++;
  }
  sm_picture565(picture);
  return true;
}

// The game reads a whole TamaSma Card with its picture black before it asks "MAX 3 USES" (a few seconds here). So that the board does not
// look dead: true while the picture is black and the game has read from the card within the last moment.
static bool cardReadGoingOn(bool black) {
  static uint32_t lastReads = 0, lastReadMs = 0;
  uint32_t stats[2];
  sm_card_stats(stats);
  const uint32_t ms = millis();
  if (stats[0] != lastReads) {
    lastReads = stats[0];
    lastReadMs = ms ? ms : 1;
  }
  return black && lastReadMs && sm_card_in() && ms - lastReadMs < CARD_READ_SHOWN_MS;
}

// The game reads a TamaSma card, its picture black: the menus' loading look over it, the title, the line and the bar in the Menu colour
// (the owner, 1 January: "Reading the card..." stood there in the panel library's own letters). `first`: all of it; after that the bar
// alone, its block sliding. Not inlined: the renderer's own code is to stay as it is.
static __attribute__((noinline)) void showCardRead(bool first) {
  constexpr uint32_t EVERY_MS = 50;  // as the menus' own loading screens
  static uint32_t since = 0, drawn = 0;
  const uint32_t ms = millis();
  if (first)
    since = ms;
  else if (ms - drawn < EVERY_MS)
    return;
  drawn = ms;
  if (!uiWaitShow("TamaSma Card", "Reading the card", ms - since, first) && first) {  // no memory for the band: the plain words
    gfx->setTextSize(3);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(LCD_X0 + 21, LCD_Y0 + LCD_PX / 2 - 12);
    gfx->print("Reading the card...");
  }
}

static void rendererTask(void *) {
  bool current = false;       // the panel shows the last picture and the frame round it
  uint32_t again = 0;         // the picture's bands that have to be sent whether they changed or not
  bool captionShown = false;  // "Reading the card" is on the panel, over the black picture (showCardRead)
  uint32_t meterShown = 0;    // what the battery icon on the panel looks like (boardMeterLooks)
  int whiteShown = -1;        // how white the frame on the panel is (boardFlashWhite)
  for (;;) {
    if (asleep) {  // the panel goes dark and this task keeps off the buses, so the chip can nap at any moment
      if (!asleepDone) {
        boardMeterStep(false);
        gfx->displayOff();
        current = false;
        asleepDone = true;
      }
      vTaskDelay(pdMS_TO_TICKS(ASLEEP_POLL_MS));
      if (asleep)
        continue;
      gfx->displayOn();
    }
    if (parkForMenu()) {
      current = captionShown = false;  // the menu draws over everything
      vTaskDelay(1);
      continue;
    }
    const int64_t t0 = esp_timer_get_time();
    pollInputWhenDue();
    boardMeterStep(true);
    if (!current)  // back from the menu, or awake: the last picture at once, the game's next one is up to a step away
      sendPicture(BOARD_PICTURE_ALL);
    const uint32_t meter = boardMeterLooks();
    const int white = boardFlashWhite();
    if (stretched) {
      if (meter != meterShown)
        again |= BOARD_PICTURE_METER_BANDS;  // drawn again, the icon goes over them
    } else if (!current || white != whiteShown) {
      drawFrame(max(white, 0));
    } else if (meter != meterShown) {
      drawMeter();
    }
    meterShown = meter;
    whiteShown = white;
    current = true;
    if (!makePicture())
      continue;
    const int64_t t1 = esp_timer_get_time();
    pictureUs = (uint32_t)(t1 - t0) - snapWaitUs;
    frames++;
    const uint32_t changed = shown.changed(picture), bands = changed | again;
    static bool unseen = true;  // (by the Replay mod)
    unseen |= changed != 0;
    boardReplayStep(replayWanted());
    boardReplayPicture(picture, PICTURE_SIZE, false, unseen ? REPLAY_ALL_BANDS : 0);
    unseen = false;
    again = 0;
    if (bands || !skipUnchanged) {
      sendPicture(skipUnchanged ? bands : BOARD_PICTURE_ALL);
      renderUs = (uint32_t)(esp_timer_get_time() - t0);
      drawn++;
    }
    const bool caption = cardReadGoingOn(shown.black) && !menuOpen;
    if (caption)
      showCardRead(!captionShown);
    else if (captionShown)
      current = false;  // the picture is drawn whole, and the frame round it: they take the words away
    captionShown = caption;
    if (captureOut) {
      memcpy(captureOut, picture, PICTURE_SIZE * PICTURE_SIZE * 2);
      captureOut = NULL;
    }
    do {
      vTaskDelay(1);
      pollInputWhenDue();
    } while (!menuOpen && esp_timer_get_time() - t0 < frameUs);
  }
}

void screenStartTask() {
  stretched = prefs.getBool(STRETCH_KEY, false);
  xTaskCreatePinnedToCore(rendererTask, "gfx", 6144, NULL, 1, &task, 0);
}
