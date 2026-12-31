#include "menu.h"

#include <Preferences.h>
#include <SD.h>
#include <TamaBoard.h>
#include <esp_sleep.h>

#include "camera.h"
#include "game.h"
#include "input.h"
#include "pixflash.h"
#include "resume.h"
#include "screen.h"
#include "shake.h"
#include "sound.h"
#include "ui.h"
#include "usbcam.h"
#include <board_app_menu.h>  // the menu itself: the same in every app

void clocksSave();  // pix.ino

// ---- leaving the toy ---------------------------------------------------------------------------------------------------------------------------
// Every page it changed goes into its flash image, then its state into /pix.sav (it goes on from there next time), and the clocks into NVS.
// Without the state (a card error) the toy starts again from its flash next time: what it had not saved to its own flash yet is lost, as when
// the real toy's batteries come out.
static bool savedWhole;  // the last saveToy left nothing behind
static void saveToy() {
  screenshotFinish();
  savedWhole = resumeSave();
  if (!savedWhole)
    savedWhole = pixFlashWriteBack(-1) <= 0 && !pixFlashFailed();
  clocksSave();
  pixFlashRemember();
}
static void beforeRestart() {
  boardAudioOff();        // the speaker amplifier: no pop
  boardMotionSet(false);  // not every app turns it off
}
[[noreturn]] static void powerOff() {
  Serial.println("[pix] power off");
  beforeRestart();
  saveToy();
  gfx->setBrightness(0);
  delay(100);
  pmuSoftOff();  // on battery everything goes dark; B wakes it, into this app
  delay(2000);
  // Still powered (USB): deep sleep, as the Tamagotchi app does. A or C wakes it.
  Serial.println("[pix] still powered (USB): deep sleep, A or C wakes it");
#ifdef TAMA_BOARD_LCD154  // here B is a pin as well
  esp_sleep_enable_ext1_wakeup((1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B) | (1ULL << PIN_BTN_C), ESP_EXT1_WAKEUP_ANY_LOW);
#else
  esp_sleep_enable_ext1_wakeup((1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_C), ESP_EXT1_WAKEUP_ANY_LOW);
#endif
  esp_deep_sleep_start();
}

// ---- the Pix's own rows ------------------------------------------------------------------------------------------------------------------------
static void versionValue(char *out, size_t size) {
  strlcpy(out, game().name, size);
}
// The other Pix (game.h): this app starts again and opens that game's file.
static const char *switchVersion() {
  const PixGame &other = gameAt((gameIndex() + 1) % gameCount());
  pixFlashLock();
  const bool there = SD.exists(other.romPath);
  pixFlashUnlock();
  if (!there) {
    static char missing[40];
    snprintf(missing, sizeof missing, "%s is not on the card.", other.romPath);
    return missing;
  }
  Serial.printf("[pix] switching to %s\n", other.name);
  gameChoose((gameIndex() + 1) % gameCount());
  leaveFor(other.name);
  return nullptr;
}

static void cameraValue(char *out, size_t size) {
  snprintf(out, size, "%.14s", cameraRandom() ? "Random" : *cameraName() ? cameraName() : "None");
}
static const char *nextCamera() {
  cameraNext();
  return cameraCount() || *cameraName() ? nullptr : "Add pictures to /pix_camera.";
}

#if PIX_USB_CAMERA  // (usbcam.h: not in the released build)
static UsbCamResult usbCamera = USBCAM_NOT_LOOKED;
static bool looking = false;
static void usbCameraValue(char *out, size_t size) {
  strlcpy(out, looking ? "looking..." : usbCamera == USBCAM_NOT_LOOKED ? "look for it" : usbCamera == USBCAM_FOUND ? "found" : "not found", size);
}
static const char *lookForUsbCamera() {
  static char text[84];
  char line[40], second[40];
  UsbCamInfo info;
  looking = true;
  pageList.showRow(pageList.selected);
  saveToy();  // the USB host is new here: should it bring the board down, the toy goes on from this moment
  usbCamera = usbCamLook(&info);
  resumeDrop();
  looking = false;
  usbCamText(usbCamera, info, line, second);
  Serial.printf("[usbcam] %s %s\n", line, second);
  strlcpy(text, second[0] ? second : line, sizeof text);
  return text;
}
#endif

// ---- the menu ------------------------------------------------------------------------------------------------------------------------------------
static bool takeCard() {
  if (!pixFlashCardThere())
    return false;
  pixFlashLock();
  return true;
}
static const AppMenuRow ROWS[] = {
    {"Pix version", versionValue, switchVersion},
    {"Camera picture", cameraValue, nextCamera},
#if PIX_USB_CAMERA
    {"USB camera", usbCameraValue, lookForUsbCamera},
#endif
};
static const AppMenu MENU = {
    .title = [] { return game().name; },
    .rows = ROWS,
    .rowCount = sizeof ROWS / sizeof ROWS[0],
    .brightnessKey = "pxbrt",
    .volumeName = soundVolumeName,
    .nextVolume = soundNextVolume,
    .takeCard = takeCard,
    .giveCard = pixFlashUnlock,
    .isPlaying = [](const BoardGame &g) { return g.app == BOARD_APP_PIX && (g.version == BOARD_PIX_AS_LEFT || g.version == gameIndex()); },
    .romPath = [] { return game().romPath; },
    .save = saveToy,
    .beforeRestart = beforeRestart,
    .powerOff = powerOff,
    .usbFrom = BOARD_USB_FROM_PIX,
    .serialLine = consoleInMenu,
};

void menuBegin() {
  appMenuBegin(MENU);
}
int menuBrightness() {
  return brightness;
}
void menuPrepare() {
  appMenuPrepare();
}
bool menuPreparing() {
  return appMenuReading();
}
void menuAwaitGames() {
  appMenuAwaitGames();
}
void menuCardChanged() {
  appMenuCardChanged();
}
constexpr uint32_t UPDATE_WAIT_MS = 120000;
static uint32_t updateSaveMs;  // 0: none is waiting for its update
bool menuSaveToy() {
  saveToy();
  updateSaveMs = millis() | 1;
  return savedWhole;
}
void menuForgetUpdateSave() {
  if (updateSaveMs && millis() - updateSaveMs > UPDATE_WAIT_MS) {
    updateSaveMs = 0;
    resumeDrop();
  }
}
void menuRun() {
  Serial.println("[pix] menu open");
  appMenuRun();
  Serial.println("[pix] menu closed");
}

bool menuListsOpen() {
  const bool open = openPanel(false);
  if (!open)
    closePanel();
  return open;
}
int menuList(const char *title, int count, int selected, void (*text)(int row, char *name, size_t nameSize, char *state, size_t stateSize)) {
  static PlainList list;
  list.title = title;
  list.text = text;
  list.count = count;
  const int row = runPlainList(list, selected);
  return row == BACK ? -1 : row;
}
void menuListsClose() {
  closePanel();
}
