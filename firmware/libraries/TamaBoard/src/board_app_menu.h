// The menu of the Smart's and the Pix's apps (C held for 1.5 s), over the game being played: the Tamagotchi app's, page by page and word
// by word (its menus.cpp), so that every game on the board has the same one. Included once by each app's menu.cpp, after its own ui.h,
// screen.h and input.h, which have the same functions in both. What differs between the two is in AppMenu.
//
// It answers at once. While it is open the picture's task is off the panel (screenSetMenuOpen), and the loop here reads the keys, the glass
// and the battery itself, a few hundred times a second. A key draws and sends only the rows it changes. What has to come from the card is
// read ahead of time by a task of its own: the list of games once, at a quiet moment after the start, and the pictures beside a list, the
// ones above and below the selection too, while the menu is open.
#pragma once
#include <Preferences.h>
#include <board_frame.h>
#include <board_loading.h>
#include <board_menu_look.h>
#include <board_mods.h>
#include <board_replay.h>
#include <board_motion.h>
#include <board_serial.h>
#include <board_shake.h>
#include <board_volume.h>

#include <atomic>

extern Preferences prefs;  // the app's, on the "tama" namespace they all share

struct AppMenuRow {  // a setting of the game's own
  const char *label;
  void (*value)(char *out, size_t size);  // what stands beside it, or nullptr
  const char *(*choose)();                // B on it: a red line to show under the rows, or nullptr. It may open a list (runPlainList)
};

struct AppMenu {
  const char *(*title)();                 // the game's name, as the game list has it
  const AppMenuRow *rows;                 // its own settings: on "Game specific settings", or on the menu itself when there is only one
  int rowCount;
  const char *brightnessKey;              // NVS
  int (*volume)();                        // board_volume.h: 0 to VOLUME_STEPS
  void (*setVolume)(int steps);           // saved, with a short beep at it
  bool (*takeCard)();                     // the card is the caller's until giveCard(). False: there is none to read
  void (*giveCard)();
  bool (*isPlaying)(const BoardGame &g);  // is this the game being played?
  const char *(*romPath)();               // its file: its picture in the list goes by that name
  void (*save)();                         // all of the game, before the board restarts into another app
  void (*forGame)();              // may be null: called before save when another game was picked, not for the USB drive
  void (*beforeRestart)();                // the sound and the sensor off
  void (*powerOff)();                     // saves and switches off
  BoardUsbFrom usbFrom;
  void (*serialLine)();                   // what comes over the serial port that is not for the menu
};

static const AppMenu *app = nullptr;
static uint16_t *canvas = nullptr;  // while the menu is open

// ---- the screen ----------------------------------------------------------------------------------------------------------------------------
constexpr int BRIGHTNESS_STEPS = 5, BRIGHTNESS_DEFAULT = 3, BRIGHTNESS_STEP = 51;
static int brightness = BRIGHTNESS_DEFAULT;

void menuScreenApply() {  // board_menu.h: the menu dims, then goes dark, when no key is pressed for long
  gfx->setBrightness(menuScreenBrightness(brightness * BRIGHTNESS_STEP));
}

static void nextBrightness() {
  brightness = brightness % BRIGHTNESS_STEPS + 1;
  menuScreenApply();
  prefs.putUChar(app->brightnessKey, (uint8_t)brightness);
}

constexpr auto toPanel = [](int x0, int y0, int w, int h, auto fill) { screenFill(x0, y0, w, h, fill); };

static void blackPanel() {
  screenFill(0, 0, UI_W, UI_H, [](uint16_t *out, int, int rows) { memset(out, 0, (size_t)rows * UI_W * 2); });
}

static uint32_t sheetsShown = 0;  // for whoever has to know whether another screen was over its own

// A part of the sheet drawn afresh and sent: rows [y0, y1), columns [x0, x1). `draw` may draw the whole screen, the rest is left out.
template <class Draw>
static void show(int y0, int y1, Draw draw, int x0 = MENU_SHEET_X, int x1 = MENU_SHEET_X + MENU_SHEET_W) {
  uiClipRows(y0, y1);
  uiClipCols(x0, x1);
  if (y0 == MENU_KEPT_TOP && y1 == MENU_KEPT_BOTTOM)
    menuLookSheet();
  else
    uiFillRect(x0, y0, x1 - x0, y1 - y0, MENU_SHEET);
  draw();
  uiClipCols(0, UI_W);
  uiClipRows(0, UI_H);
  uiPush(canvas, y0, y1 - y0, x0, x1 - x0);
}
template <class Draw>
static void showSheet(Draw draw) {
  sheetsShown++;
  show(MENU_KEPT_TOP, MENU_KEPT_BOTTOM, draw);
}
static bool inBand(int top, int h) {  // is a row among those being drawn?
#ifdef TAMA_BOARD_LCD154
  return uiRowsDrawn(top, h);
#endif
  return top < uiClipBottom() && top + h > uiClipTop();
}

// The frame round the sheet: the border a little darker than over the game, and the battery icon, which the first page always has.
static bool onFirstPage = false;
static uint32_t meterShown = 0;

#ifdef TAMA_BOARD_LCD154
// The sheet covers the whole screen: no frame round it, and the battery icon stands beside the first page's title, where the Tamagotchi app has it.
constexpr int METER_IN_MENU_X = 340, METER_IN_MENU_Y = 24;  // on the canvas
static void drawPage();

static void drawMeterInMenu() {
  for (int y = 0; y < BOARD_METER_H; y++) {
    if (METER_IN_MENU_Y + y < uiClipTop() || METER_IN_MENU_Y + y >= uiClipBottom())
      continue;
    alignas(4) uint16_t row[BOARD_METER_W] = {};
    boardMeterOver(row, BOARD_METER_X, BOARD_METER_Y + y, BOARD_METER_W, true);
    boardSwapPixels(canvas + (size_t)(METER_IN_MENU_Y + y) * UI_W + METER_IN_MENU_X, row, BOARD_METER_W);
  }
}
static void showFrame() {
  meterShown = boardMeterLooks(onFirstPage);
}
static void keepMeter() {
  const uint32_t looks = boardMeterLooks(onFirstPage);
  if (looks == meterShown)
    return;
  meterShown = looks;
  if (onFirstPage)
    show(MENU_KEPT_TOP, MENU_ROWS_TOP, drawPage);
}
#else

static void showFrame() {
  meterShown = boardMeterLooks(onFirstPage);
  boardFramePushAll(toPanel, screenStretched() ? 16 : 5, 0, onFirstPage);
}
static void keepMeter() {
  const uint32_t looks = boardMeterLooks(onFirstPage);
  if (looks == meterShown)
    return;
  meterShown = looks;
  boardFramePush(toPanel, BOARD_METER_X, BOARD_METER_Y, BOARD_METER_W, BOARD_METER_H, screenStretched() ? 16 : 5, 0, onFirstPage);
}
#endif

// ---- the keys, the glass and the serial port ---------------------------------------------------------------------------------------------------
static uint8_t keyBits() {
  const RawKeys k = inputKeys();
  return (k.a ? MENU_KEY_A : 0) | (k.b ? MENU_KEY_B : 0) | (k.c ? MENU_KEY_C : 0);
}

// Testing: 'U' sends the sheet as it is on the panel, "[ui]#" and 480 x 480 RGB565, black where the frame is.
static void sendCanvas() {
  Serial.print("[ui]#");
#ifdef TAMA_BOARD_LCD154
  for (int y = 0; y < UI_H; y++) {  // the sheet is all of it
    if (!boardSerialSend((const uint8_t *)(canvas + (size_t)y * UI_W), UI_W * 2))
      return;
  }
  return;
#endif
  uint16_t row[UI_W];
  for (int y = 0; y < UI_H; y++) {
    memset(row, 0, sizeof row);
    if (y >= MENU_KEPT_TOP && y < MENU_KEPT_BOTTOM)
      memcpy(row + MENU_SHEET_X, canvas + (size_t)y * UI_W + MENU_SHEET_X, MENU_SHEET_W * 2);
    if (!boardSerialSend((const uint8_t *)row, sizeof row))
      return;
  }
}

static void serviceSerial() {
  boardSerialTick();
  while (Serial.available()) {
    const int ch = Serial.peek();
    if (ch != 'U' && ch != '\n' && ch != '\r' && !strchr("abcCt", ch)) {
      app->serialLine();
      continue;
    }
    Serial.read();
    if (ch == 'U')
      sendCanvas();
    else
      menuSerialKey(ch);
  }
}

// The rows take no taps: the menus of every app are worked with the keys (the owner, 15 November; TOUCH_FEATURE is the Tamagotchi app's word for
// it). A finger only brings the light back.
constexpr bool MENU_TAPS = false;

struct Look {
  uint8_t events;  // MENU_*
  bool tapped;     // a finger came down, at (x, y) of the panel
  int x, y;
};
static MenuKeys keys;

static void keysAfresh() {  // another screen: a key still down from the one before does nothing on it
  menuKeysBeginWith(&keys, keyBits());
}

// One look at everything that can happen, for every screen here.
static Look look(bool touch = true) {
  delay(menuScreenLevel == MENU_SCREEN_FULL ? 2 : 20);
  inputPoll(touch);
  boardMeterStep(true);
  keepMeter();
  serviceSerial();
  const bool lit = menuScreenLevel == MENU_SCREEN_FULL;
  Look l = {};
  l.events = menuKeysPollWith(&keys, keyBits());
  if (inputMenuTap(&l.x, &l.y)) {
    menuScreenWake();
    l.tapped = MENU_TAPS && lit;  // on a dim or dark screen a tap only brings it back, like a key
    if (l.tapped)
      menuTimingFrom();
  }
  return l;
}

// ---- lists -----------------------------------------------------------------------------------------------------------------------------------
static bool armed = false;  // the row selected was pressed once and asks to be pressed again (Power off, Load files via USB)

struct List {
  int top, step, visible;  // where the first row starts, how high a row is, how many are shown
  int left, right;         // the columns the rows have to themselves
  int count = 0, selected = 0, scroll = 0;
  void (*draw)() = nullptr;  // the whole screen

  void select(int row) {
    selected = row;
    scroll = menuLookScroll(selected, visible, count);
  }
  int topOf(int row) const {
    return top + (row - scroll) * step;
  }
  int rowAt(int x, int y) const {
    const int row = y < top ? -1 : scroll + (y - top) / step;
    return x >= left && x < right && row >= 0 && row < min(count, scroll + visible) ? row : -1;
  }
  void showRow(int row) const {
    show(topOf(row), topOf(row) + step, draw, left, right);
  }
};
enum { NOTHING = -1, BACK = -2 };  // or the row that was chosen

// One look at the keys and the glass. A move is on the panel when this returns.
static int step(List &l) {
  const Look seen = look();
  int next = menuStep(l.selected, seen.events, l.count);
  bool choose = seen.events & MENU_CHOOSE, back = seen.events & MENU_BACK;
  if (seen.tapped) {
    const int row = l.rowAt(seen.x, seen.y);
    if (row >= 0)
      next = row;
    choose |= row >= 0;
    back |= seen.y < MENU_KEPT_TOP || seen.y >= MENU_KEPT_BOTTOM;  // above or below the sheet
  }
  if (next != l.selected) {
    const int before = l.selected, scrollBefore = l.scroll;
    armed = false;
    l.select(next);
    if (l.scroll != scrollBefore) {
      show(l.top, l.top + l.visible * l.step, l.draw, l.left, l.right);
    } else if (next - before == 1 || before - next == 1) {  // neighbours in one piece: a push takes as long as the panel's refresh (board_pace.h)
      const int first = min(before, next);
      show(l.topOf(first), l.topOf(first + 2), l.draw, l.left, l.right);
    } else {
      l.showRow(before);
      l.showRow(next);
    }
  }
  return back ? BACK : choose && l.count ? l.selected : NOTHING;
}

// A list of the game's own, on a sheet of its own (the TamaSma Cards): seven rows, then it scrolls.
struct PlainList : List {
  const char *title;
  void (*text)(int row, char *name, size_t nameSize, char *state, size_t stateSize);  // a row, and its state on the right ("in"), if it has one
  const char *help[2] = {nullptr, nullptr};                                           // under the rows
};
static const PlainList *plainList = nullptr;  // the one on the screen

static void drawPlainList() {
  const PlainList &l = *plainList;
  menuLookTitle(l.title);
  menuLookScrollBar(l.top, l.visible * l.step, l.visible, l.count, l.scroll);
  for (int i = l.scroll; i < min(l.count, l.scroll + l.visible); i++) {
    if (!inBand(l.topOf(i), l.step))
      continue;
    char name[64] = "", state[20] = "";
    l.text(i, name, sizeof name, state, sizeof state);
    menuLookRow(l.topOf(i), l.step, i == l.selected, name, state, false, true);
  }
  if (!inBand(MENU_FOOT_TOP, MENU_KEPT_BOTTOM - MENU_FOOT_TOP))
    return;
  if (l.help[0])
    menuLookHelp(l.help[0], l.help[1]);
  menuLookHints(MENU_CHOOSE_WORD);
}

// Shows it with row `selected` selected: the row that was chosen, or BACK.
__attribute__((unused)) static int runPlainList(PlainList &l, int selected) {
  l.top = MENU_ROW_TOP;
  l.step = MENU_LIST_ROW_H;
  l.visible = MENU_LIST_ROWS;
  l.left = MENU_SHEET_X;
  l.right = MENU_SHEET_X + MENU_SHEET_W;
  l.draw = drawPlainList;
  l.select(selected);
#ifdef TAMA_BOARD_LCD154
  onFirstPage = false;  // the battery icon stands on that page's own title line
#endif
  plainList = &l;
  showSheet(drawPlainList);
  keysAfresh();
  for (;;) {
    const int row = step(l);
    if (row != NOTHING)
      return row;
  }
}

// ---- read from the card ahead of time ----------------------------------------------------------------------------------------------------------
// All the games on the board, as the Tamagotchi app lists them (board_games.h). Kept: a few KB of PSRAM.
struct Games {
  BoardGame list[BOARD_GAMES_MAX];
  uint8_t view[BOARD_GAMES_MAX];  // where each is listed: its card folder, else its family
  int count;
};
static Games *games = nullptr;
static std::atomic<bool> gamesRead{false}, gamesStale{false};  // the list is there; files came onto the card while it was being read
static std::atomic<int> filesSeen{0}, gamesFound{0};
static std::atomic<bool> gamesBeingRead{false};
static int filesLastTime = 0;

static void readGames() {
  if (!games)
    games = (Games *)heap_caps_calloc(1, sizeof *games, MALLOC_CAP_SPIRAM);
  if (!games)
    return;
  gamesStale = false;
  gamesBeingRead = true;
  filesSeen = 0;  // (a second read does not start with the first one's numbers on the loading screen)
  gamesFound = 0;
  const uint32_t t0 = millis();
  static bool card;
  card = app->takeCard();
  games->count = boardGamesList(games->list, BOARD_GAMES_MAX, [](int seen, int found) {
    filesSeen = seen;
    gamesFound = found;
    if (card) {  // whoever waits for the card gets it between two files
      app->giveCard();
      delay(1);
      app->takeCard();
    }
  });
  if (card)
    app->giveCard();
  for (int i = 0; i < games->count; i++)
    games->view[i] = boardGameView(games->list[i]);
  filesLastTime = filesSeen;
  Serial.printf("[menu] %d games on %d files read in %lu ms\n", games->count, (int)filesSeen, (unsigned long)(millis() - t0));
  gamesRead = !gamesStale;
  gamesBeingRead = false;
}

// The pictures of the game list and of the border list, 128 x 128: the last few read. A picture that is wanted is never written over.
constexpr int PICTURE_SIDE = BOARD_PREVIEW_SIZE, PICTURES = 6, WANTED = 3;
constexpr size_t PICTURE_PIXELS = (size_t)PICTURE_SIDE * PICTURE_SIDE;
static_assert(PICTURE_SIDE == BOARD_BORDER_PICTURE, "one size for both lists");
constexpr int NO_PICTURE = -1, OWN_PICTURE = -2, FIRST_BORDER = 1000;  // else a game's number in the list, or a border's from FIRST_BORDER on
struct Picture {
  int item;
  bool good;
};
static Picture pictures[PICTURES];
static uint16_t *picturePixels = nullptr;  // PICTURES of them, while the menu is open
static int wanted[WANTED] = {NO_PICTURE, NO_PICTURE, NO_PICTURE};
static bool reader = false, readerNeeded = false;  // the task is there; it is to stay for the pictures
static portMUX_TYPE readerLock = portMUX_INITIALIZER_UNLOCKED;

struct Borders {
  char name[BOARD_BORDER_MAX][BOARD_BORDER_NAME];
  int count;
};
static Borders *borders = nullptr;  // while the menu is open
static const char *borderName(int row) {
  return row ? borders->name[row - 1] : "";  // the first row is no border
}

static bool isWanted(int item) {
  return item != NO_PICTURE && (item == wanted[0] || item == wanted[1] || item == wanted[2]);
}
static Picture *pictureOf(int item) {
  for (Picture &p : pictures) {
    if (p.item == item)
      return &p;
  }
  return nullptr;
}

// Reads the first picture that is wanted and not there yet. False: there is none.
static bool readPicture() {
  static int oldest = 0;
  int item = NO_PICTURE;
  portENTER_CRITICAL(&readerLock);
  for (int k = 0; k < WANTED && item == NO_PICTURE && picturePixels; k++) {
    if (wanted[k] != NO_PICTURE && !pictureOf(wanted[k]))
      item = wanted[k];
  }
  if (item != NO_PICTURE) {
    while (isWanted(pictures[oldest].item))
      oldest = (oldest + 1) % PICTURES;
    pictures[oldest].item = NO_PICTURE;
  }
  portEXIT_CRITICAL(&readerLock);
  if (item == NO_PICTURE)
    return false;
  uint16_t *const pixels = picturePixels + oldest * PICTURE_PIXELS;
  bool good = false;
  if (app->takeCard()) {
    good = item >= FIRST_BORDER ? boardBorderPicture(borderName(item - FIRST_BORDER), pixels) : boardPreviewLoad(games->list[item], pixels);
    app->giveCard();
  }
  portENTER_CRITICAL(&readerLock);
  pictures[oldest] = {item, good};
  portEXIT_CRITICAL(&readerLock);
  oldest = (oldest + 1) % PICTURES;
  return true;
}

static void readerTask(void *) {
  for (int tries = 0; !gamesRead && tries < 3; tries++)
    readGames();
  for (;;) {
    portENTER_CRITICAL(&readerLock);
    const bool stay = readerNeeded;
    void *const pixels = stay ? nullptr : picturePixels, *const names = stay ? nullptr : borders;
    if (!stay) {
      reader = false;
      picturePixels = nullptr;
      borders = nullptr;
    }
    portEXIT_CRITICAL(&readerLock);
    if (!stay) {
      free(pixels);
      free(names);
      vTaskDelete(nullptr);
    }
    if (!readPicture())
      vTaskDelay(2);
  }
}

// `stay`: until readerDone(). Without the memory for the task the lists read the card themselves (readHere).
static void readerStart(bool stay) {
  portENTER_CRITICAL(&readerLock);
  readerNeeded = stay;
  const bool start = !reader;
  reader = true;
  portEXIT_CRITICAL(&readerLock);
  if (start && xTaskCreatePinnedToCore(readerTask, "menucard", 6144, nullptr, 1, nullptr, 0) != pdPASS)
    reader = false;
}
static void readHere() {
  if (reader)
    return;
  if (!gamesRead)
    readGames();
  else
    readPicture();
}

static bool readerBegin() {  // the menu opens
  uint16_t *const pixels = (uint16_t *)heap_caps_malloc(PICTURES * PICTURE_PIXELS * 2, MALLOC_CAP_SPIRAM);
  Borders *const names = (Borders *)heap_caps_calloc(1, sizeof(Borders), MALLOC_CAP_SPIRAM);
  if (!pixels || !names) {
    free(pixels);
    free(names);
    return false;
  }
  portENTER_CRITICAL(&readerLock);
  void *const pixelsBefore = picturePixels, *const namesBefore = borders;  // the menu before this one closed a moment ago
  if (!pixelsBefore) {
    picturePixels = pixels;
    borders = names;
    for (Picture &p : pictures)
      p = {NO_PICTURE, false};
  }
  readerNeeded = true;
  portEXIT_CRITICAL(&readerLock);
  if (pixelsBefore && namesBefore) {
    free(pixels);
    free(names);
  }
  readerStart(true);
  return true;
}
static void readerDone() {  // the menu closes: the task gives the memory back when it is done with it
  portENTER_CRITICAL(&readerLock);
  readerNeeded = false;
  for (int &w : wanted)
    w = NO_PICTURE;
  const bool mine = !reader;
  void *const pixels = mine ? picturePixels : nullptr, *const names = mine ? borders : nullptr;
  if (mine) {
    picturePixels = nullptr;
    borders = nullptr;
  }
  portEXIT_CRITICAL(&readerLock);
  free(pixels);
  free(names);
}

// ---- a list with a picture beside it: the games and the borders -------------------------------------------------------------------------------
constexpr int PICTURE_X = MENU_PICTURE_X, PICTURE_Y = MENU_PICTURE_Y;
struct PictureList : List {
  const char *title;
  void (*text)(int row, char *name, size_t nameSize, char *tag, size_t tagSize, bool *opens);
  int (*picture)(int row);
  int pictureShown = NO_PICTURE;  // on the panel now
  bool pictureKnown = false;      // ... or nothing yet
};
static PictureList *pictureList = nullptr;  // the one on the screen

static void drawPictureList() {
  PictureList &l = *pictureList;
  menuLookTitle(l.title);
  menuLookScrollBar(l.top, l.visible * l.step - 8, l.visible, l.count, l.scroll);
  for (int i = l.scroll; i < min(l.count, l.scroll + l.visible); i++) {
    const int top = l.topOf(i);
    if (!inBand(top, l.step))
      continue;
    char name[BOARD_BORDER_NAME] = "", tag[20] = "";
    bool opens = false;
    l.text(i, name, sizeof name, tag, sizeof tag, &opens);
    menuLookGameRow(top, name, tag, opens, i == l.selected);
  }
  if (inBand(MENU_FOOT_TOP, MENU_KEPT_BOTTOM - MENU_FOOT_TOP))
    menuLookHints(l.count ? MENU_CHOOSE_WORD : nullptr);
}

// The selected row's picture, as soon as it is there. Until then the one before stays.
static void keepPicture() {
  constexpr int S = PICTURE_SIDE;
  PictureList &l = *pictureList;
  const int item = l.count ? l.picture(l.selected) : NO_PICTURE;
  if (l.pictureKnown && item == l.pictureShown)
    return;
  portENTER_CRITICAL(&readerLock);
  wanted[0] = max(item, NO_PICTURE);
  for (int k = 1; k < WANTED; k++) {
    const int beside = l.count ? (l.selected + (k == 1 ? 1 : l.count - 1)) % l.count : 0;
    wanted[k] = l.count ? max(l.picture(beside), NO_PICTURE) : NO_PICTURE;
  }
  const Picture *const p = item >= 0 ? pictureOf(item) : nullptr;
  portEXIT_CRITICAL(&readerLock);
  if (item >= 0 && !p)
    return;
  const uint16_t *const pixels = item == OWN_PICTURE ? screenPicture() : p && (p->good || item >= FIRST_BORDER) ? picturePixels + (p - pictures) * PICTURE_PIXELS : nullptr;
  uiFillRect(PICTURE_X, PICTURE_Y, S, S, MENU_SHEET);
  if (pixels) {
#ifdef TAMA_BOARD_LCD154
    uiPicture(PICTURE_X, PICTURE_Y, S, S, pixels);
#else
    for (int y = 0; y < S; y++)
      memcpy(canvas + (size_t)(PICTURE_Y + y) * UI_W + PICTURE_X, pixels + (size_t)y * S, S * 2);
#endif
  }
  if (!pixels || item >= FIRST_BORDER)
    uiStrokeRound(PICTURE_X, PICTURE_Y, S, S, MENU_BAR_RADIUS, 2, MENU_TRACK);
  if (item >= FIRST_BORDER && (item == FIRST_BORDER || !p->good)) {
    uiText(UI_FONT_SMALL, PICTURE_X + 12, PICTURE_Y + S - 20, item == FIRST_BORDER ? "No border" : "Can't read", MENU_QUIET);
  } else if (!pixels && l.count) {  // never played here yet: how it gets its picture
    uiText(UI_FONT_SMALL, PICTURE_X + 12, PICTURE_Y + S - 42, "Play for a", MENU_QUIET);
    uiText(UI_FONT_SMALL, PICTURE_X + 12, PICTURE_Y + S - 20, "preview", MENU_QUIET);
  }
  uiPush(canvas, PICTURE_Y, S, PICTURE_X, S);
  l.pictureShown = item;
  l.pictureKnown = true;
}

static void openPictureList(PictureList &l, int selected) {
  l.top = MENU_GAME_ROW_TOP;
  l.step = MENU_GAME_ROW_H;
  l.visible = MENU_GAME_ROWS;
  l.left = MENU_GAME_BAR_X - 8;  // beside the picture
  l.right = MENU_SHEET_X + MENU_SHEET_W;
  l.draw = drawPictureList;
  l.select(selected);
  l.pictureKnown = false;
  pictureList = &l;
  showSheet(drawPictureList);
  keepPicture();
}
static int stepPictureList(PictureList &l) {
  const int chosen = step(l);
  keepPicture();
  readHere();
  return chosen;
}

// ---- Game selection ----------------------------------------------------------------------------------------------------------------------------
static const char *note = nullptr;  // a red line under the page's rows, until another is selected or chosen

static struct GameRows {
  int16_t row[BOARD_GAMES_MAX];  // a game's number, or -view for a family or a card folder, which opens
  uint8_t open;                  // the one that is open, or BOARD_GROUP_NONE
} *gameRows = nullptr;  // in PSRAM, kept
static PictureList gameList;

static void gameText(int row, char *name, size_t nameSize, char *tag, size_t tagSize, bool *opens) {
  const int16_t r = gameRows->row[row];
  boardGamesRowText(games->list, games->count, r, gameRows->open, name, nameSize, tag, tagSize);
  *opens = r < 0;
  if (r >= 0 && !strcmp(tag, games->list[r].tag))  // the handheld: the title says it
    tag[0] = 0;
}

// This game's own picture is the one on its screen now, unless there is nothing to see on it: it sleeps or has not drawn yet.
static bool nothingOnScreen = false;
static void lookAtScreen() {
  const uint16_t *const p = screenPicture();
  size_t same = 1;
  while (same < PICTURE_PIXELS && p[same] == p[0])
    same++;
  nothingOnScreen = same == PICTURE_PIXELS;
}

// A family or folder shows the game being played if it is in there, else its first.
static int gamePicture(int row) {
  int g = gameRows->row[row];
  if (g < 0) {
    const uint8_t view = (uint8_t)-g;
    g = NO_PICTURE;
    for (int i = 0; i < games->count; i++) {
      if (boardViewHolds(view, games->view[i]) && (g < 0 || app->isPlaying(games->list[i])))
        g = i;
    }
  }
  if (g >= 0 && app->isPlaying(games->list[g]) && !nothingOnScreen)
    return OWN_PICTURE;
  return g >= 0 && boardPreviewMaybe(games->list[g]) ? g : NO_PICTURE;
}

static void openGames(uint8_t view, int16_t selectRow = 0) {
  gameRows->open = view;
  gameList.title = view ? boardViewName(view) : "Game selection";
  gameList.text = gameText;
  gameList.picture = gamePicture;
  gameList.count = boardGamesView(games->view, games->count, view, gameRows->row, BOARD_GAMES_MAX);
  int selected = 0;
  for (int i = 0; i < gameList.count; i++) {
    const int16_t r = gameRows->row[i];
    if (selectRow ? r == selectRow : r >= 0 && app->isPlaying(games->list[r]))
      selected = i;
  }
  openPictureList(gameList, selected);
}

// The loading screen, from the moment something else is picked until it runs (board_loading.h), as in the Tamagotchi app.
static void showLoading(const char *name) {
  boardLoadingForget();
  boardLoadingShow(gfx, name);
  boardLoadingProgress(gfx, 5);
}
// This game is saved, with its picture for the list as it was left, and the board restarts into the app that was made the next to start.
static void leaveFor(const char *name) {  // null: what is on the screen stays there
  if (name)
    showLoading(name);
  if (!nothingOnScreen && app->takeCard()) {
    boardPreviewSave(app->romPath(), screenPicture(), PICTURE_SIDE, PICTURE_SIDE);
    app->giveCard();
  }
  app->save();
  if (name)
    boardLoadingProgress(gfx, 15);
  app->beforeRestart();
  if (name)
    boardLoadingProgress(gfx, 20);
  delay(100);
  boardLoadingBeforeRestart();
  ESP.restart();
}

// Another game. Returns when it could not be started.
static void startGame(const BoardGame &g) {
  if (!boardGamesInstalled(g)) {
    note = g.app == BOARD_APP_PIX ? "The Pix app is not installed." : g.app == BOARD_APP_SMART ? "The Smart app is not installed." : "The Tamagotchi app is not installed.";
    return;
  }
  Serial.printf("[menu] switching to %s (%s)\n", g.name, g.tag);
  if (!boardGamesStart(g, prefs)) {
    note = "That game could not be started.";
    return;
  }
  if (app->forGame)
    app->forGame();
  const bool named = g.app == BOARD_APP_TAMA;  // the Tamagotchi app is told the name; the others go by their own
  prefs.putString("ldname", named ? g.tag : "");
  leaveFor(named ? g.tag : g.name);  // the words the Tamagotchi app shows for the same pick (its lifecycle.cpp, targetName)
}

static uint32_t loadingSince = 0;
static void drawLoading() {
  char found[32] = "";
  const int n = gamesFound;
  if (n > 0)  // no "0 ROMs found" while the reader still waits for the card (the owner, 1 January: it stood there until all came at once)
    snprintf(found, sizeof found, "%d %s found", n, n == 1 ? "ROM" : "ROMs");
  menuLookTitle("Game selection");
  menuLookLoading("Looking for ROMs", filesSeen, filesLastTime, millis() - loadingSince, found);
}

// False: the list was left. True: the game being played was chosen, on with it. Choosing another game does not return.
static bool runGameList() {
  constexpr uint32_t LOADING_AFTER_MS = 150, LOADING_EVERY_MS = 50;
  bool loadingShown = false;
  uint32_t loadingDrawn = loadingSince = millis();
  keysAfresh();
  while (!gamesRead) {  // the first time, soon after the start: the task is still at it
    if (look().events & MENU_BACK)
      return false;
    const uint32_t now = millis();
    if (now - loadingSince >= LOADING_AFTER_MS && now - loadingDrawn >= LOADING_EVERY_MS) {
      show(loadingShown ? MENU_LOADING_BAND_TOP : MENU_KEPT_TOP, loadingShown ? MENU_LOADING_BAND_BOTTOM : MENU_KEPT_BOTTOM, drawLoading);
      loadingShown = true;
      loadingDrawn = now;
    }
    if (!reader)
      readGames();
    if (!games)
      return false;
  }
  if (!gameRows)
    gameRows = (GameRows *)heap_caps_calloc(1, sizeof *gameRows, MALLOC_CAP_SPIRAM);
  if (!gameRows || !games->count)
    return false;
  openGames(BOARD_GROUP_NONE);
  keysAfresh();
  for (;;) {
    const int row = stepPictureList(gameList);
    if (row == BACK) {
      if (!gameRows->open)
        return false;
      openGames(boardViewParent(gameRows->open), -(int16_t)gameRows->open);  // on the row that opened it
    } else if (row != NOTHING && gameRows->row[row] < 0) {
      openGames((uint8_t)-gameRows->row[row]);
    } else if (row != NOTHING) {
      const BoardGame &g = games->list[gameRows->row[row]];
      if (app->isPlaying(g))
        return true;
      startGame(g);
      return false;  // the note on the menu's page says why not
    }
  }
}

// ---- Border ------------------------------------------------------------------------------------------------------------------------------------
static PictureList borderList;

static void borderText(int row, char *name, size_t nameSize, char *tag, size_t tagSize, bool *) {
  strlcpy(name, row ? borderName(row) : "None", nameSize);
  strlcpy(tag, strcmp(borderName(row), boardBorderName()) ? "" : "In use", tagSize);
}

static void runBorderList() {
  if (app->takeCard()) {
    borders->count = boardBorderList(borders->name, BOARD_BORDER_MAX);
    app->giveCard();
  }
  portENTER_CRITICAL(&readerLock);  // the pictures kept from the last time may be of another brightness
  for (Picture &p : pictures)
    p.item = p.item >= FIRST_BORDER ? NO_PICTURE : p.item;
  portEXIT_CRITICAL(&readerLock);
  borderList.title = "Border";
  borderList.text = borderText;
  borderList.picture = [](int row) { return FIRST_BORDER + row; };
  borderList.count = borders->count + 1;
  int inUse = 0;
  for (int i = 1; i < borderList.count; i++) {
    if (!strcmp(borderName(i), boardBorderName()))
      inUse = i;
  }
  openPictureList(borderList, inUse);
  keysAfresh();
  for (int row = NOTHING; row != BACK;) {
    row = stepPictureList(borderList);
    if (row < 0)
      continue;
    const bool card = app->takeCard();
    const bool used = boardBorderUse(borderName(row));
    if (card)
      app->giveCard();
    if (used) {  // else not a file the board can read: its picture says so, and the list stays
      showFrame();
      break;
    }
  }
}

// ---- Screen direction ----------------------------------------------------------------------------------------------------------------------------
static void drawDirection() {
  menuLookTitle("Screen direction");
  menuLookEmpty("Is this the right way up?", nullptr);
  uiTextCentered(UI_FONT_SMALL, MENU_KEY_A_X, MENU_HINT_Y, "flip", MENU_QUIET);
  uiTextCentered(UI_FONT_SMALL, MENU_KEY_B_X, MENU_HINT_Y, MENU_CHOOSE_WORD, MENU_QUIET);
  menuLookCKey("flip", "hold: back", MENU_FAINT);
}

// A or C turns the picture round, and with it the two keys and the glass. B keeps it, C held goes back: it is as shown either way.
static void runDirection() {
  showSheet(drawDirection);
  for (bool turned = true;;) {
    if (turned) {  // the keys have changed places: the one still down is neither a new press nor a hold
      inputPoll();
      keysAfresh();
      keys.upOnRelease = true;
      turned = false;
    }
    const Look l = look();
    if (l.events & (MENU_BACK | MENU_CHOOSE))
      return;
    if (l.events & (MENU_DOWN | MENU_UP)) {
      menuHoldReset();
      boardSaveRotation(!boardRotationFlipped());
      blackPanel();
      screenApplyDirection();
      inputBegin();
      showFrame();
      showSheet(drawDirection);
      turned = true;
    }
  }
}

// ---- Shake calibration ---------------------------------------------------------------------------------------------------------------------------
static int shakes = 0;  // counted so far

static void drawShake() {
  menuLookTitle("Shake to screenshot");
#ifdef TAMA_BOARD_LCD154
  constexpr const char *FIRST_LINE = "Shake, then hold still. 3 times.";  // (as the Tamagotchi app's tutorial.cpp)
#else
  constexpr const char *FIRST_LINE = "Calibrate shake sensitivity";
#endif
  menuLookEmpty(FIRST_LINE, "Screenshots are taken by", "shaking the device.", "These are saved on the microSD card.");
  constexpr int DOT = 18, STEP = 36, Y = 282;
  for (int i = 0; i < BOARD_SHAKES; i++) {
    const int x = UI_W / 2 + (2 * i - (BOARD_SHAKES - 1)) * STEP / 2 - DOT / 2;
    if (i < shakes)
      uiFillRound(x, Y, DOT, DOT, DOT / 2, MENU_ACCENT);
    else
      uiStrokeRound(x, Y, DOT, DOT, DOT / 2, 2, MENU_THUMB);
  }
  uiTextCentered(UI_FONT_SMALL, MENU_KEY_B_X, MENU_HINT_Y, "done", MENU_QUIET);
  menuLookCKey(nullptr, "hold: back", MENU_QUIET);
}

static void runShakeCalibration() {
  const bool wasOn = boardMotionOn();
  boardMotionSet(true);
  boardShakeCalibrateBegin(millis());
  shakes = 0;
  showSheet(drawShake);
  keysAfresh();
  for (uint32_t readMs = 0;;) {
    if (look().events & (MENU_BACK | MENU_CHOOSE))
      break;
    const uint32_t now = millis();
    int16_t xyz[3];
    if (now - readMs < BOARD_MOTION_EVERY_MS || !boardMotionRead(xyz))
      continue;
    readMs = now;
    const int counted = boardShakeCalibrate(xyz, now);
    if (counted != shakes) {
      shakes = counted;
      menuScreenWake();
      showSheet(drawShake);
    }
  }
  boardMotionSet(wasOn);
}

// ---- Touch calibration ---------------------------------------------------------------------------------------------------------------------------
// Four crosses, tapped one after the other, then dots under the finger to see whether it is right. As in the Tamagotchi app (its
// calibration.cpp), whose result it shares.
constexpr int CROSSES[4][2] = {{60, 60}, {420, 60}, {420, 420}, {60, 420}};
constexpr int SAVE_X = 140, SAVE_Y = 400, SAVE_W = 200, SAVE_H = 56;
constexpr float CROSS_ERROR_PX = 30;  // more than this: a finger missed a cross, once more

static void showPanel() {
  uiPush(canvas, 0, UI_H, 0, UI_W);
}

static void showCross(int k) {
  const int x = CROSSES[k][0], y = CROSSES[k][1];
  uiFillRect(0, 0, UI_W, UI_H, MENU_SHEET);
  uiFillRect(x - 26, y - 2, 52, 4, UI_WHITE);
  uiFillRect(x - 2, y - 26, 4, 52, UI_WHITE);
  uiStrokeRound(x - 16, y - 16, 32, 32, 16, 3, MENU_ACCENT);
  char count[24];
  snprintf(count, sizeof count, "Cross %d of 4", k + 1);
  menuLookEmpty("Tap the centre of the cross", "Hold your finger there for a moment.", count);
  menuLookHelp("C cancels.");
  showPanel();
}

// Where the finger is held, in the touch chip's own numbers: the middle of 30 readings. False: C.
static bool rawTouch(int out[2]) {
  constexpr int READINGS = 30;
  int x, y, n = 0;
  long sumX = 0, sumY = 0;
  while (!touchReadRaw(&x, &y)) {
    if (look(false).events & MENU_UP)
      return false;
  }
  menuScreenWake();
  delay(60);  // the finger settles
  for (int i = 0; i < READINGS; i++, delay(8)) {
    if (touchReadRaw(&x, &y)) {
      sumX += x;
      sumY += y;
      n++;
    }
  }
  while (touchReadRaw(&x, &y))
    delay(10);
  delay(150);
  if (!n)
    return rawTouch(out);
  out[0] = (int)(sumX / n);
  out[1] = (int)(sumY / n);
  return true;
}

static bool touchIsRight() {  // the dots: B or the Save button keeps it, C calibrates again
  uiFillRect(0, 0, UI_W, UI_H, MENU_SHEET);
  menuLookTitle("Draw to check");
  menuLookEmpty("Draw with your finger", "The dots should land right under it.");
  menuLookHelp("B or Save keeps it.", "C calibrates again.");
  uiFillRound(SAVE_X, SAVE_Y, SAVE_W, SAVE_H, MENU_BAR_RADIUS, MENU_ACCENT);
  uiTextCentered(UI_FONT_BODY, UI_W / 2, SAVE_Y + 36, "Save", MENU_ON_ACCENT);
  showPanel();
  keysAfresh();
  for (const uint32_t shownMs = millis();;) {
    const uint8_t events = look(false).events;
    if (events & (MENU_CHOOSE | MENU_UP))
      return events & MENU_CHOOSE;
    int x, y;
    if (!touchRead(&x, &y))
      continue;
    menuScreenWake();
    if (x >= SAVE_X && x < SAVE_X + SAVE_W && y >= SAVE_Y && y < SAVE_Y + SAVE_H) {
      if (millis() - shownMs > 600)
        return true;
      continue;
    }
    constexpr int DOT = 12, BOX = 16;
    uiFillRound(x - DOT / 2, y - DOT / 2, DOT, DOT, DOT / 2, MENU_ACCENT);
    uiPush(canvas, constrain((y - BOX / 2) & ~1, 0, UI_H - BOX), BOX, constrain((x - BOX / 2) & ~1, 0, UI_W - BOX), BOX);
  }
}

static void runTouchCalibration() {
  float before[6], fit[6], worst;
  touchGetCalibration(before);
  menuCKeyOnSheet = false;  // C cancels at once here, no box fills
  keysAfresh();
  for (;;) {
    int raw[4][2];
    for (int k = 0; k < 4; k++) {
      showCross(k);
      if (!rawTouch(raw[k])) {
        touchUseCalibration(before);
        return;
      }
    }
    if (!touchFitCalibration(raw, CROSSES, fit, &worst) || worst > CROSS_ERROR_PX)
      continue;
    Serial.printf("[touch] calibrated, off by %.1f px at most\n", worst);
    touchUseCalibration(fit);
    if (touchIsRight()) {
      touchSaveCalibration(fit);
      while (touchRead(&raw[0][0], &raw[0][1]))  // the finger on Save is not a tap on the menu
        delay(10);
      return;
    }
  }
}

// ---- Load files via USB --------------------------------------------------------------------------------------------------------------------------
// Only the Tamagotchi app has the USB drive (board_games.h). These are its first screens (its menus.cpp, drawUsbScreen): B saves the game and
// restarts into that app, which shows the rest and comes back here afterwards.
static enum { USB_INTRO, USB_SAVING, USB_NO_APP } usbScreen;

static void drawUsb() {
  menuLookTitle("Load files via USB");
  if (usbScreen == USB_INTRO) {
    menuLookEmpty("Use the microSD card on a PC", "Plug the device into a computer to copy", "ROMs and DLC onto the microSD card.",
                  "The game pauses until you finish.");
    menuLookHelp("Press B to connect.");
    menuLookHints(MENU_CHOOSE_WORD, false);
  } else if (usbScreen == USB_SAVING) {
    menuLookEmpty("Saving your game...", "");
  } else {
    menuLookEmpty("Not available", "The Tamagotchi app is not installed.");
    menuLookHints(nullptr, false);
  }
}

static void runUsb() {
  usbScreen = USB_INTRO;
  showSheet(drawUsb);
  keysAfresh();
  for (;;) {
    const uint8_t events = look().events;
    if (events & MENU_BACK)
      return;
    if (usbScreen != USB_INTRO || !(events & MENU_CHOOSE))
      continue;
    const bool there = boardUsbHandOver(prefs, app->usbFrom);
    usbScreen = there ? USB_SAVING : USB_NO_APP;
    showSheet(drawUsb);
    if (there) {
      Serial.println("[menu] Load files via USB: saving, then the Tamagotchi app runs the drive");
      leaveFor(nullptr);
    }
  }
}

// ---- the pages ---------------------------------------------------------------------------------------------------------------------------------
enum Row : uint8_t {
  ROW_GAME, ROW_THIS_GAME, ROW_SETTINGS, ROW_USB, ROW_POWER_OFF, ROW_BACK,
  ROW_SCREEN_PAGE, ROW_BORDER_PAGE, ROW_DEVICE_PAGE, ROW_MODS_PAGE,
  ROW_BRIGHTNESS, ROW_VOLUME, ROW_STRETCH, ROW_BATTERY_ICON, ROW_DIRECTION,
  ROW_BORDER, ROW_BORDER_LEVEL, ROW_BORDER_SHARED,
  ROW_COLOUR, ROW_SHAKE_SHOT, ROW_SHAKE_CAL, ROW_TOUCH_CAL,
  ROW_MOD_EZGOTCHI, ROW_MOD_REPLAY,  // Settings > Mods, boxes to tick
  ROW_EZGOTCHI,      // while it is ticked: among the game's own rows
  ROW_OWN  // the game's own, from here on
};
static const char *const LABELS[ROW_OWN] = {
    "Game selection", "Game specific settings", "Settings", "Load files via USB", "Power off", "Back",
    "Screen & sound", "Border", "Device", "Mods",
    "Brightness", "Volume", "Stretch to fit", "Battery icon", "Screen direction",
    "Border", "Border brightness", "Border for",
    "Menu colour", "Shake screenshot", "Shake calibration", "Touch calibration",
    MOD_NAMES[MOD_EZGOTCHI], MOD_NAMES[MOD_REPLAY], EZGOTCHI_ROW};
enum Page : uint8_t { PAGE_MENU, PAGE_GAME, PAGE_SETTINGS, PAGE_SCREEN, PAGE_BORDER, PAGE_DEVICE, PAGE_MODS, PAGE_COUNT };
struct PageRows {
  const char *title;
  Page parent;   // where Back goes ...
  uint8_t from;  // ... onto the row that opened this page
  uint8_t rows[7];
  int count;
};
static const PageRows PAGES[PAGE_COUNT] = {
    {nullptr, PAGE_MENU, ROW_BACK, {ROW_GAME, ROW_THIS_GAME, ROW_SETTINGS, ROW_USB, ROW_POWER_OFF, ROW_BACK}, 6},
    {"Game settings", PAGE_MENU, ROW_THIS_GAME, {}, 0},  // the game's own, and Back
    {"Settings", PAGE_MENU, ROW_SETTINGS, {ROW_SCREEN_PAGE, ROW_BORDER_PAGE, ROW_DEVICE_PAGE, ROW_MODS_PAGE, ROW_BACK}, 5},
    {"Screen & sound", PAGE_SETTINGS, ROW_SCREEN_PAGE, {ROW_BRIGHTNESS, ROW_VOLUME, ROW_STRETCH, ROW_BATTERY_ICON, ROW_DIRECTION, ROW_BACK}, 6},
    {"Border", PAGE_SETTINGS, ROW_BORDER_PAGE, {ROW_BORDER, ROW_BORDER_LEVEL, ROW_BORDER_SHARED, ROW_BACK}, 4},
    {"Device", PAGE_SETTINGS, ROW_DEVICE_PAGE, {ROW_COLOUR, ROW_SHAKE_SHOT, ROW_SHAKE_CAL, ROW_TOUCH_CAL, ROW_BACK}, 5},
    {"Mods", PAGE_SETTINGS, ROW_MODS_PAGE, {ROW_MOD_EZGOTCHI, ROW_MOD_REPLAY, ROW_BACK}, 3},
};
static int rowMod(uint8_t row) {  // -1: not a mod's
  return row == ROW_MOD_EZGOTCHI ? MOD_EZGOTCHI : row == ROW_MOD_REPLAY ? MOD_REPLAY : -1;
}
static Page page = PAGE_MENU;
static uint8_t pageRows[12];
constexpr uint8_t NO_ROW = 0xFF;
static List pageList;

static void rowValue(uint8_t row, char *out, size_t size) {
  switch (row) {
    case ROW_BRIGHTNESS: snprintf(out, size, "%d%%", brightness * 100 / BRIGHTNESS_STEPS); break;
    case ROW_VOLUME: boardVolumeText(app->volume(), out, size); break;
    case ROW_STRETCH: strlcpy(out, screenStretched() ? "On" : "Off", size); break;
    case ROW_BATTERY_ICON: strlcpy(out, boardMeterModeName(), size); break;
    case ROW_DIRECTION: strlcpy(out, boardRotationFlipped() ? "Flipped" : "Normal", size); break;
    case ROW_BORDER: strlcpy(out, boardBorderName()[0] ? boardBorderName() : "None", size); break;
    case ROW_BORDER_LEVEL: snprintf(out, size, "%d%%", boardBorderPercent()); break;
    case ROW_BORDER_SHARED: strlcpy(out, boardBorderShared() ? "All games" : "This game", size); break;
    case ROW_COLOUR: strlcpy(out, menuLookAccentName(), size); break;
    case ROW_SHAKE_SHOT: strlcpy(out, boardShakeEnabled() ? "On" : "Off", size); break;
    case ROW_EZGOTCHI: boardEzgotchiValue(out, size); break;
    default:
      if (row >= ROW_OWN && app->rows[row - ROW_OWN].value)
        app->rows[row - ROW_OWN].value(out, size);
  }
}

#define TAMACUBE_TEXT(x) TAMACUBE_TEXT_OF(x)
#define TAMACUBE_TEXT_OF(x) #x

static void drawPage() {
#ifdef TAMA_BOARD_LCD154
  if (page == PAGE_MENU) {
    menuLookTitle(app->title());
    drawMeterInMenu();
  } else {
    menuLookTitle(PAGES[page].title);
  }
#else
  menuLookTitle(page == PAGE_MENU ? app->title() : PAGES[page].title);
#endif
#ifdef TAMACUBE_VERSION  // tools/build.py: the Tamagotchi app's version.h
  if (page == PAGE_SETTINGS)
    menuLookTitleNote("V" TAMACUBE_TEXT(TAMACUBE_VERSION));
#endif
  const List &l = pageList;
  menuLookScrollBar(l.top, l.visible * l.step, l.visible, l.count, l.scroll);
  for (int i = l.scroll; i < l.scroll + l.visible; i++) {
    if (!inBand(l.topOf(i), l.step))
      continue;
    const uint8_t row = pageRows[i];
    const bool on = i == l.selected, asks = armed && on;
    char value[32] = "";
    if (asks)
      strlcpy(value, "Press B again", sizeof value);
    else
      rowValue(row, value, sizeof value);
    menuLookRow(l.topOf(i), l.step, on, row >= ROW_OWN ? app->rows[row - ROW_OWN].label : LABELS[row], value, asks && row == ROW_POWER_OFF);
    if (rowMod(row) >= 0)
      menuLookTickBox(l.topOf(i), l.step, on, boardModOn((BoardMod)rowMod(row)));
  }
  if (!inBand(MENU_FOOT_TOP, MENU_KEPT_BOTTOM - MENU_FOOT_TOP))
    return;
  if (note)
    menuLookHelp(note, nullptr, true);
  else if (const int mod = rowMod(pageRows[l.selected]); mod >= 0)
    menuLookHelp(MOD_LINES[mod][0], MOD_LINES[mod][1]);
  menuLookHints(MENU_CHOOSE_WORD);
}

// The running game's own rows: the app's, and Ezgotchi's while that mod is on.
static int ownRows(uint8_t *out) {
  int n = 0;
  for (; n < app->rowCount; n++)
    out[n] = (uint8_t)(ROW_OWN + n);
  if (boardEzgotchiShown())
    out[n++] = ROW_EZGOTCHI;
  return n;
}

// Another page, on its first row or on `on`; or, back from a page, on the row that opened it.
static void openPage(Page to, uint8_t on = NO_ROW) {
  const uint8_t openedBy = on != NO_ROW ? on : to == PAGES[page].parent && page != PAGE_MENU ? PAGES[page].from : NO_ROW;
  const bool wasFirst = page == PAGE_MENU;
  page = to;
  int n = 0;
  auto add = [&](uint8_t row) {
    if ((row == ROW_SHAKE_SHOT || row == ROW_SHAKE_CAL) && !boardMotionFound())
      return;
#ifdef TAMA_BOARD_LCD154
    if (row == ROW_TOUCH_CAL)
      return;  // its touch chip counts in the LCD's own pixels: nothing to calibrate
#endif
    pageRows[n++] = row;
  };
  uint8_t own[sizeof pageRows];
  const int owns = ownRows(own);
  if (page == PAGE_GAME) {
    for (int i = 0; i < owns; i++)
      add(own[i]);
    add(ROW_BACK);
  }
  for (int i = 0; i < PAGES[page].count; i++) {
    const uint8_t row = PAGES[page].rows[i];
    if (row != ROW_THIS_GAME || owns > 1)
      add(row);
    else if (owns == 1)
      add(own[0]);
  }
  List &l = pageList;
  l.top = MENU_ROW_TOP;
  l.step = n > 6 ? MENU_LIST_ROW_H : MENU_PAGE_ROW_H;
  l.visible = min(n, MENU_LIST_ROWS);
  l.left = MENU_SHEET_X;
  l.right = MENU_SHEET_X + MENU_SHEET_W;
  l.count = n;
  l.draw = drawPage;
  int selected = 0;
  for (int i = 0; i < n; i++) {
    if (pageRows[i] == openedBy)
      selected = i;
  }
  l.select(selected);
  armed = false;
  note = nullptr;
  onFirstPage = page == PAGE_MENU;
  showSheet(drawPage);
  if (onFirstPage != wasFirst)
    keepMeter();
  keysAfresh();
}

static void showNote() {
  show(MENU_FOOT_TOP, MENU_KEPT_BOTTOM, drawPage);
}

static void drawVolume() {
  char text[8];
  boardVolumeText(app->volume(), text, sizeof text);
  menuLookVolume(app->volume(), text);
}
static void runVolume() {
  showSheet(drawVolume);
  keysAfresh();
  for (;;) {
    const uint8_t events = look().events;
    if (events & (MENU_BACK | MENU_UP))
      return;
    const int steps = menuVolumeStep(app->volume(), events);
    if (steps == app->volume())
      continue;
    app->setVolume(steps);
    show(MENU_VOLUME_ROWS_TOP, MENU_VOLUME_ROWS_BOTTOM, drawVolume);
  }
}

// B on a row. False: the menu closes.
static bool choose(uint8_t row) {
  const uint32_t sheetsBefore = sheetsShown;
  const bool noteBefore = note;
  note = nullptr;
  switch (row) {
    case ROW_THIS_GAME: openPage(PAGE_GAME); return true;
    case ROW_SETTINGS: openPage(PAGE_SETTINGS); return true;
    case ROW_SCREEN_PAGE: openPage(PAGE_SCREEN); return true;
    case ROW_BORDER_PAGE: openPage(PAGE_BORDER); return true;
    case ROW_DEVICE_PAGE: openPage(PAGE_DEVICE); return true;
    case ROW_MODS_PAGE: openPage(PAGE_MODS); return true;
    case ROW_BACK:
      if (page == PAGE_MENU)
        return false;
      openPage(PAGES[page].parent);
      return true;
    case ROW_GAME:
      onFirstPage = false;
      if (runGameList())
        return false;
      break;
    case ROW_USB:
      onFirstPage = false;
      runUsb();
      break;
    case ROW_POWER_OFF:
      if (armed) {
        blackPanel();
        app->powerOff();
      }
      armed = true;
      break;
    case ROW_BRIGHTNESS: nextBrightness(); break;
    case ROW_VOLUME: runVolume(); break;
    case ROW_STRETCH:
      screenSetStretched(!screenStretched());
      showFrame();
      break;
    case ROW_BATTERY_ICON: boardMeterNextMode(); break;
    case ROW_DIRECTION: runDirection(); break;
    case ROW_BORDER: runBorderList(); break;
    case ROW_BORDER_LEVEL:
      boardBorderNextPercent();
      showFrame();
      break;
    case ROW_BORDER_SHARED: boardBorderSetShared(!boardBorderShared()); break;
    case ROW_COLOUR:
      menuLookSetAccent((menuAccentIndex + 1) % MENU_ACCENT_COUNT);
      prefs.putUChar(MENU_ACCENT_KEY, menuAccentIndex);
      break;
    case ROW_SHAKE_SHOT: boardShakeSetEnabled(!boardShakeEnabled()); break;
    case ROW_SHAKE_CAL: runShakeCalibration(); break;
    case ROW_MOD_EZGOTCHI:
    case ROW_MOD_REPLAY: {
      const BoardMod mod = (BoardMod)rowMod(pageRows[pageList.selected]);
      boardModSet(mod, !boardModOn(mod));
      break;
    }
    case ROW_EZGOTCHI: note = boardEzgotchiGive(); break;
    case ROW_TOUCH_CAL:
      runTouchCalibration();  // over the whole panel
      showFrame();
      showSheet(drawPage);
      break;
    default: note = app->rows[row - ROW_OWN].choose();
  }
  if (sheetsShown != sheetsBefore || onFirstPage != (page == PAGE_MENU)) {  // another screen was over the page
    onFirstPage = page == PAGE_MENU;
    showSheet(drawPage);
    keepMeter();
    keysAfresh();
  } else {
    pageList.showRow(pageList.selected);
    if (note || noteBefore)
      showNote();
  }
  return true;
}

// ---- the menu ------------------------------------------------------------------------------------------------------------------------------------
// At the app's start, once its settings are open: the menu's colour and the brightness chosen.
static void appMenuBegin(const AppMenu &menu) {
  app = &menu;
  menuLookSetAccent(prefs.getUChar(MENU_ACCENT_KEY, 0));
  brightness = prefs.getUChar(app->brightnessKey, BRIGHTNESS_DEFAULT);
  if (brightness < 1 || brightness > BRIGHTNESS_STEPS)
    brightness = BRIGHTNESS_DEFAULT;
  boardLoadingPanelTake();  // the loading screen's task is still drawing its bar: one at a time on the panel
  menuScreenApply();
  boardLoadingPanelGive();
}

// Reads the list of games ahead of time, in a task of its own: once, when the app has nothing better to do with the card. Until
// appMenuReading() is false again the chip must not nap.
static void appMenuPrepare() {
  if (!gamesRead)
    readerStart(false);
}
static bool appMenuReading() {
  return reader;
}
// The web page asks for the games while the menu's own list is being read (both note the card's folders): it waits for that to be over.
static void appMenuAwaitGames() {
  for (const uint32_t t0 = millis(); gamesBeingRead && millis() - t0 < 10000;)
    delay(5);
}
// Files came onto the card some other way than by taking it out: the list of games is read again when it is next wanted.
static void appMenuCardChanged() {
  gamesStale = true;
  gamesRead = false;
}

// The panel is the menu's, and the game stands still. False: no memory for it.
static bool openPanel(bool firstPage) {
  screenSetMenuOpen(true);
  boardReplayStop();  // the menu needs the Replay mod's memory: it records again afterwards
  canvas = uiCanvasAlloc();
  if (!canvas)
    return false;
  uiSetTarget(canvas);
  onFirstPage = firstPage;
  lookAtScreen();
  boardMeterStep(true);
  showFrame();
  return true;
}
static void closePanel() {
  uiCanvasFree(canvas);
  canvas = nullptr;
  menuScreenWake();
  screenSetMenuOpen(false);
}

// Opens the menu over the game, and returns when it is closed.
static void appMenuRun() {
  menuTimingFrom();
  if (openPanel(true) && readerBegin()) {
    page = PAGE_MENU;
    openPage(PAGE_MENU);
    uint32_t modsNews = boardModsNews();
    for (bool open = true; open;) {
      const int before = pageList.selected, row = step(pageList);
      if ((note || page == PAGE_MODS) && pageList.selected != before) {  // (each mod has its own lines there)
        note = nullptr;
        showNote();
      }
      if (row == BACK && page == PAGE_MENU)
        open = false;
      else if (row == BACK)
        openPage(PAGES[page].parent);
      else if (row != NOTHING)
        open = choose(pageRows[row]);
      else if (boardModsNews() != modsNews)  // the web page switched a mod: the rows again
        openPage(page, pageRows[pageList.selected]);
      modsNews = boardModsNews();  // (the menu's own changes are drawn with the row)
      readHere();
    }
    readerDone();
  } else {
    Serial.println("[menu] no memory for the menu");
  }
  closePanel();
}
