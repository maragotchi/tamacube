#include "menu.h"

#include <Preferences.h>
#include <TamaBoard.h>
#include <board_replay.h>
#include <board_shot.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#ifdef TAMA_BOARD_LCD154
#include <esp_sleep.h>
#endif

#include "../core/smart_if.h"
#include "cardslot.h"
#include "console.h"
#include "input.h"
#include "motion.h"
#include "resume.h"
#include "romcache.h"
#include "screen.h"
#include "sound.h"
#include "ui.h"
#include <board_app_menu.h>  // the menu itself: the same in every app

void clocksSave();  // smart.ino

constexpr uint8_t IMAGE_MAGIC = 0xE9;

// ---- Speed -------------------------------------------------------------------------------------------------------------------------------------
// Fast menus: the game's own menus answer in half a second instead of 1.4 s (sm_set_fast_menus), the rest at the toy's pace. Toy: all of it as
// on the toy. Fast: everything, the games too, at 60 steps a second instead of the toy's 34.6.
constexpr const char *SPEED_KEY = "smspeed", *OLD_FAST_KEY = "smfast";  // the old one knew Toy and Fast only
constexpr double TOY_STEPS_PER_SECOND = 34.6, FAST_STEPS_PER_SECOND = 60.0;
enum Speed : uint8_t { SPEED_FAST_MENUS, SPEED_TOY, SPEED_FAST, SPEEDS };
static uint8_t speed = SPEED_FAST_MENUS;

static void useSpeed() {
  sm_set_frame_hz(speed == SPEED_FAST ? FAST_STEPS_PER_SECOND : TOY_STEPS_PER_SECOND);
  sm_set_fast_menus(speed != SPEED_TOY);
}
static void readSpeed() {
  speed = prefs.getUChar(SPEED_KEY, prefs.getBool(OLD_FAST_KEY, false) ? SPEED_FAST : SPEED_FAST_MENUS);
  if (speed >= SPEEDS)
    speed = SPEED_FAST_MENUS;
  useSpeed();
}
static void speedValue(char *out, size_t size) {
  static const char *const NAMES[SPEEDS] = {"Fast menus", "Original", "Fast"};  // ("Toy" until 1 January: the owner)
  strlcpy(out, NAMES[speed], size);
}
static const char *nextSpeed() {
  speed = (speed + 1) % SPEEDS;
  prefs.putUChar(SPEED_KEY, speed);
  useSpeed();
  return nullptr;
}

// ---- TamaSma Card ------------------------------------------------------------------------------------------------------------------------------
// The cards on the microSD card, and "No card" first. B: that card goes into the game's slot, or the slot is emptied.
struct Cards {
  char names[CARD_SLOT_MAX_FILES][CARD_SLOT_NAME_BYTES];
  char message[48];  // why a card could not be put in
};
static Cards *cards = nullptr;  // in PSRAM, kept from the first time on

static void cardText(int row, char *name, size_t nameSize, char *state, size_t stateSize) {
  const char *const card = row ? cards->names[row - 1] : "";
  strlcpy(name, row ? card : "No card", nameSize);
  if (!strcmp(cardSlotName(), card))
    strlcpy(state, row ? "in" : "empty", stateSize);
}

static const char *chooseCard() {
  if (!cards)
    cards = (Cards *)heap_caps_malloc(sizeof *cards, MALLOC_CAP_SPIRAM);
  if (!cards)
    return "No memory for the list.";
  static PlainList list;
  const int count = cardSlotScan(cards->names, CARD_SLOT_MAX_FILES);
  list.title = "TamaSma Card";
  list.text = cardText;
  list.count = count + 1;
  list.help[0] = count ? nullptr : "No cards in /dlc_smart yet.";
  list.help[1] = count ? nullptr : "tools/smart_cards.py adds them.";
  int inSlot = 0;
  for (int i = 1; i <= count; i++) {
    if (!strcmp(cardSlotName(), cards->names[i - 1]))
      inSlot = i;
  }
  const int row = runPlainList(list, inSlot);
  if (row == 0)
    cardSlotRemove();
  else if (row > 0 && !cardSlotInsert(cards->names[row - 1], cards->message, sizeof cards->message))
    return cards->message;
  return nullptr;
}

// ---- leaving the game --------------------------------------------------------------------------------------------------------------------------
// Every page the game changed goes into /smart.bin, then its state into /smart.sav (it goes on from there next time), and the clocks into NVS.
//
// Another game and a power off leave no state on purpose: the game comes back restarted, at its CONTINUE / RESET ALL, from its own save, as the
// Pix and the games of the Tamagotchi app do (the owner, 31 December 2026). It saves itself at every change of screen (PC, 31 December: both
// save pages written on each of them, none while it idles), so what is lost is where it stood on the screen it was left on.
// The USB drive and an update from the web page still go on from the same moment.
static bool savedWhole;  // the last saveGame left nothing behind
static bool restartNext = false;
static void comeBackRestarted() {
  restartNext = true;
}
static void saveGame() {
  while (boardShotWaiting() || boardReplaySaving())
    delay(2);  // a screenshot, or a replay, is still being written
  boardReplayStop();
  if (restartNext)
    resumeDrop();
  savedWhole = !restartNext && resumeSave();
  if (!savedWhole) {
    romCacheSaveAll();
    savedWhole = !romCacheDirty();
  }
  clocksSave();
}
static void beforeRestart() {
  boardAudioOff();         // the speaker amplifier: no pop
  boardMotionSet(false);  // not every app turns it off
}
[[noreturn]] static void powerOff() {
  Serial.println("[smart] power off");
  boardAudioOff();
  comeBackRestarted();
  saveGame();
  gfx->setBrightness(0);
  pmuSoftOff();  // B wakes it
#ifdef TAMA_BOARD_LCD154  // it has no power chip: on USB it stays powered, and sleeps as the Tamagotchi app does
  delay(2000);
  Serial.println("[smart] still powered (USB): deep sleep, any key wakes it");
  esp_sleep_enable_ext1_wakeup((1ULL << PIN_BTN_A) | (1ULL << PIN_BTN_B) | (1ULL << PIN_BTN_C), ESP_EXT1_WAKEUP_ANY_LOW);
  esp_deep_sleep_start();
#endif
  for (;;)
    delay(1000);
}

// ---- the menu ------------------------------------------------------------------------------------------------------------------------------------
static bool takeCard() {  // the card is mounted only while the game runs from it
  if (!romCacheOnCard())
    return false;
  romCacheLock();
  return true;
}
static const AppMenuRow ROWS[] = {{"TamaSma Card", nullptr, chooseCard}, {"Speed", speedValue, nextSpeed}};
static const AppMenu MENU = {
    .title = [] { return "Smart"; },
    .rows = ROWS,
    .rowCount = sizeof ROWS / sizeof ROWS[0],
    .brightnessKey = "smbrt",
    .volume = soundVolume,
    .setVolume = soundSetVolume,
    .takeCard = takeCard,
    .giveCard = romCacheUnlock,
    .isPlaying = [](const BoardGame &g) { return g.app == BOARD_APP_SMART; },
    .romPath = [] { return romCachePath(); },
    .save = saveGame,
    .forGame = comeBackRestarted,
    .beforeRestart = beforeRestart,
    .powerOff = powerOff,
    .usbFrom = BOARD_USB_FROM_SMART,
    .serialLine = [] { consoleHandleLine(true); },
};

void menuBegin() {
  appMenuBegin(MENU);
  readSpeed();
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
bool menuSaveGame() {
  saveGame();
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
  Serial.println("[smart] menu open");
  appMenuRun();
  Serial.println("[smart] menu closed");
}

void switchToTamagotchiApp(bool save) {
  Serial.printf("[smart] switching to the Tamagotchi app%s\n", save ? "" : " (from a stop screen: nothing is saved)");
  const bool menuWasOpen = screenMenuOpen();
  screenSetMenuOpen(true);
  blackPanel();  // while it saves, as when the Tamagotchi app switches games
  if (save) {
    comeBackRestarted();  // as Game selection with another game picked
    saveGame();
  }
  prefs.putBool("pickgame", true);   // the Tamagotchi app opens its game list first (the same "tama" namespace)
  prefs.putBool("fromsmart", true);  // ... with the Smart marked as the game being played
  const esp_partition_t *app = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
  uint8_t first = 0;
  if (!app || esp_partition_read(app, 0, &first, 1) != ESP_OK || first != IMAGE_MAGIC || esp_ota_set_boot_partition(app) != ESP_OK) {
    Serial.println("[smart] the Tamagotchi app is not installed");
    restartNext = false;  // the game goes on here
    prefs.putBool("pickgame", false);
    prefs.putBool("fromsmart", false);
    gfx->setTextSize(3);
    gfx->setTextColor(0xFFFF);
    gfx->setCursor(30, 220);
    gfx->print("Tamagotchi app missing");
    delay(2500);
    blackPanel();
    if (!menuWasOpen)
      screenSetMenuOpen(false);
    return;
  }
  beforeRestart();
  delay(100);
  ESP.restart();
}
