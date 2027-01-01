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
//
// Another game, the other Pix and a power off leave no state on purpose: the toy comes back restarted, from its own save, as the games of the
// Tamagotchi app do (the owner, 5 and 31 December). It saves itself after nearly everything done with it, so a minute or two is lost at most.
// The USB drive and an update from the web page still go on from the same moment.
static bool savedWhole;  // the last saveToy left nothing behind
static bool restartNext = false;
static void comeBackRestarted() {
  restartNext = true;
}
static void saveToy() {
  screenshotFinish();
  if (restartNext)
    resumeDrop();
  savedWhole = !restartNext && resumeSave();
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
  comeBackRestarted();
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
// Speed. Fast menus: a tap acts after 0.05 s; the toy itself waits 0.16 s and for the button to be let go (pix_quick_taps). Toy: as on the toy.
constexpr const char *TOY_SPEED_KEY = "pxtoyspeed";
static volatile bool quickTaps = true;

bool menuQuickTaps() {
  return quickTaps;
}
static void speedValue(char *out, size_t size) {
  strlcpy(out, quickTaps ? "Fast menus" : "Original", size);  // ("Toy" until 1 January: the owner)
}
static const char *nextSpeed() {
  quickTaps = !quickTaps;
  prefs.putBool(TOY_SPEED_KEY, !quickTaps);
  return nullptr;
}

// What is drawn on the border: "Photo", and A, B and C (the owner, 31 December 2026). Their places on the glass work either way.
static void shutterValue(char *out, size_t size) {
  strlcpy(out, screenShutterShown() ? "On" : "Off", size);
}
static const char *nextShutter() {
  screenShowShutter(!screenShutterShown());
  return nullptr;
}
static void keysValue(char *out, size_t size) {
  strlcpy(out, screenKeysShown() ? "On" : "Off", size);
}
static const char *nextKeys() {
  screenShowKeys(!screenKeysShown());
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
    {"Camera picture", cameraValue, nextCamera},
    {"Speed", speedValue, nextSpeed},
    {"Shutter button", shutterValue, nextShutter},
    {"Buttons", keysValue, nextKeys},
#if PIX_USB_CAMERA
    {"USB camera", usbCameraValue, lookForUsbCamera},
#endif
};
static const AppMenu MENU = {
    .title = [] { return game().name; },
    .rows = ROWS,
    .rowCount = sizeof ROWS / sizeof ROWS[0],
    .brightnessKey = "pxbrt",
    .volume = soundVolume,
    .setVolume = soundSetVolume,
    .takeCard = takeCard,
    .giveCard = pixFlashUnlock,
    .isPlaying = [](const BoardGame &g) { return g.app == BOARD_APP_PIX && (g.version == BOARD_PIX_AS_LEFT || g.version == gameIndex()); },
    .romPath = [] { return game().romPath; },
    .save = saveToy,
    .forGame = comeBackRestarted,
    .beforeRestart = beforeRestart,
    .powerOff = powerOff,
    .usbFrom = BOARD_USB_FROM_PIX,
    .serialLine = consoleInMenu,
};

void menuBegin() {
  quickTaps = !prefs.getBool(TOY_SPEED_KEY, false);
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
