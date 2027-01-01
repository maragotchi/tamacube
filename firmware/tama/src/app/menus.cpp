#include "menus.h"
#include "mono_lcd.h"

#include "audio.h"
#include "battery_meter.h"
#include "bezel.h"
#include "boardtime.h"
#include "calibration.h"
#include "card_mods.h"
#include "setup_wizard.h"
#include "tutorial.h"
#include "buttons.h"
#include "console.h"
#include "display.h"
#include "dlc.h"
#include "dlc_menu.h"
#include "game.h"
#include "power.h"
#include "preview.h"
#include "replay.h"
#include "romcard.h"
#include "e0c6.h"
#include <SD.h>
#include "tamago.h"
#include <TamaBoard.h>
#include <board_games.h>
#include "ui.h"
#include "lifecycle.h"
#include "usbdrive.h"
#include "shake.h"
#include "version.h"
#include "app.h"
#include <board_menu_look.h>
#include <board_mods.h>
#include <board_serial.h>
#include <board_touch.h>
#include <board_volume.h>

// ---- layout ------------------------------------------------------------------------------------------------------------------

// The positions, colours and pieces of the menus are TamaBoard's board_menu_look.h: the same in every app.
constexpr int MENU_BOTTOM_EDGE = MENU_KEPT_BOTTOM;                    // a tap above the sheet or below it closes the menu
constexpr int ROWS_Y0 = MENU_ROWS_TOP, ROWS_Y1 = MENU_KEPT_BOTTOM;  // the sheet below its title

// The game list: the chosen game's picture on the left, the rows on the right (the owner picked this layout, 18 November).
constexpr int SWITCH_ROW_TOP = MENU_GAME_ROW_TOP, SWITCH_ROW_H = MENU_GAME_ROW_H, SWITCH_VISIBLE_ROWS = MENU_GAME_ROWS;
constexpr int SWITCH_ROW_X = MENU_GAME_BAR_X, SWITCH_ROW_W = MENU_GAME_BAR_W;
constexpr int PREVIEW_X = MENU_PICTURE_X, PREVIEW_Y = MENU_PICTURE_Y;  // BOARD_PREVIEW_SIZE square
constexpr int LIST_MOVE_BOTTOM = SWITCH_ROW_TOP + SWITCH_VISIBLE_ROWS * SWITCH_ROW_H;  // below the last row: only the key hints
constexpr int SETTINGS_ROW_TOP = MENU_ROW_TOP;
constexpr int FIGURE_ROWS = MENU_LIST_ROWS;

constexpr uint32_t TAP_POLL_MS = 15;  // the touch controller is read at most this often
constexpr uint32_t NOTE_SHOWN_MS = 1800;
constexpr uint32_t SERIAL_KEY_MS = 150;  // length of a key press injected over the serial port

// ---- shared pieces -------------------------------------------------------------------------------------------------------------

// What is seen round the sheet, in the rows being drawn: the border as chosen, a bit softer than live, or black. The sheet lies exactly
// over the game's square: nothing of the game is seen.
static void drawFrame(uint16_t *canvas) {
#ifdef TAMA_BOARD_LCD154
  return;  // the sheet covers the whole screen there (ui.cpp)
#endif
  static_assert(MENU_SHEET_X == LCD_X0 && MENU_SHEET_Y == LCD_Y0 && MENU_SHEET_W == LCD_PX && MENU_SHEET_H == LCD_PX, "the sheet covers the game");
  for (int y = uiClipTop(); y < uiClipBottom(); y++) {
    const bool besideSheet = y >= MENU_SHEET_Y && y < MENU_SHEET_Y + MENU_SHEET_H;
    uint16_t *row = canvas + (size_t)y * UI_W;
    for (int x = 0; x < UI_W; x++) {
      if (besideSheet && x == MENU_SHEET_X)
        x += MENU_SHEET_W;
      row[x] = bezelTheme ? uiBlend(bezelDim(bezelPixel(bezelTheme, x, y)), 0, 5) : 0;
    }
  }
}

static bool canvasStale = false;  // the test switch went back from strips to the whole canvas: what it holds is a strip's leftovers

static void drawPanel(uint16_t *canvas, bool full) {
  const bool wholeClip = uiClipTop() == 0 && uiClipBottom() == UI_H;
  if (uiStrips())  // a strip of the screen at a time (ui.h): the background of its rows again, whatever was asked for
    full = true;
  else if (canvasStale) {
    full = true;
    canvasStale = !wholeClip;
  }
  // The canvas still holds the last full drawing, and what a key press changes is all on the sheet: only the rows being drawn go black
  // again. (Until 24 December the sheet with its frame was kept in 369 KB of memory of its own and copied back, which took longer than
  // painting it.)
  if (full)
    drawFrame(canvas);
  menuLookSheet();
}

// Rows of the sheet to the panel: all of its columns, or some.
static void pushSheet(uint16_t *canvas, int y0, int y1, int x0 = MENU_SHEET_X, int x1 = MENU_SHEET_X + MENU_SHEET_W) {
  uiPushSheet(canvas, y0, y1 - y0, x0, x1);
}

// The rows that change with one key. On the 2.16 they go to the panel in one piece, with what lies between them: a push crosses the sheet at the pace
// of the panel's refresh however many rows it has (13 ms, board_pace.h), and one after the other they took two or three times that. Elsewhere, and
// when the menu is drawn in strips, each goes out as soon as it is drawn.
class RowsTogether {
 public:
  RowsTogether(uint16_t *canvas, int x0 = MENU_SHEET_X, int x1 = MENU_SHEET_X + MENU_SHEET_W) : canvas(canvas), x0(x0), x1(x1) {}
  ~RowsTogether() {
    if (bottom > top)
      pushSheet(canvas, top, bottom, x0, x1);
  }
  void drawn(int y0, int y1) {
#ifdef PANEL_BY_COLUMNS
    if (!uiStrips()) {
      top = min(top, y0);
      bottom = max(bottom, y1);
      return;
    }
#endif
    pushSheet(canvas, y0, y1, x0, x1);
  }

 private:
  uint16_t *canvas;
  int x0, x1, top = UI_H, bottom = 0;
};

// After drawing with a new title on the sheet that is there (full = false): the title and everything under it.
static void pushWithTitle(uint16_t *canvas) {
  pushSheet(canvas, MENU_KEPT_TOP, ROWS_Y1);
}

static void pushPanel(uint16_t *canvas, bool full) {
  if (full)
    uiPush(canvas, 0, UI_H);
  else
    pushSheet(canvas, ROWS_Y0, ROWS_Y1);
}

void menuDrawPanel(uint16_t *canvas, bool full) {
  drawPanel(canvas, full);
}

void menuPushPanel(uint16_t *canvas, bool full) {
  pushPanel(canvas, full);
}

// Serial test input inside a menu: a / b / c press that key, C holds C long enough to go back, U dumps the canvas.
static void serviceSerial(const uint16_t *canvas) {
  boardSerialTick();
  while (Serial.available()) {
    const int ch = Serial.read();
    if (ch == 'a' || ch == 'b' || ch == 'c')
      buttonsInject(ch == 'a' ? KEY_A : ch == 'b' ? KEY_B : KEY_C, SERIAL_KEY_MS);
    if (ch == 'C')
      buttonsInject(KEY_C, MENU_BACK_HOLD_MS + 200);
    if (ch == 'R') {  // test: strips of 64 rows although the canvas is whole, and back
      const bool strips = !uiStrips();
      uiForceStrips(strips ? 64 : 0);
      canvasStale = true;
      Serial.printf("[ui] test: the menus are drawn %s\n", strips ? "in strips of 64 rows" : "whole again");
    }
    if (ch == 't')
      menuSerialKey(ch);  // test: how long each key takes to be answered (board_menu.h)
    else if (ch == 'U')
      uiDumpCanvas(canvas);
    else if (ch != 'a' && ch != 'b' && ch != 'c' && ch != 'C' && ch != 'R')
      consoleServeFromMenu(ch);  // the web app's commands (console.cpp)
  }
}

// ---- keys ------------------------------------------------------------------------------------------------------------------

// The keys as TamaBoard's board_menu.h has them for every app; this app's buttons have the same bits (KEY_A, KEY_B, KEY_C).
void menuKeysBegin(MenuKeys *k) {
  menuKeysBeginWith(k, buttonsNow());
}

uint8_t menuKeysPoll(MenuKeys *k) {
  return menuKeysPollWith(k, buttonsNow());  // (the C key's hold box: board_menu.cpp, ui.cpp menuHoldRedraw)
}

// The menus' screen timer (TamaBoard board_menu.h): dim, then dark, at the chosen brightness.
void menuScreenApply() {
  const bool lit = menuScreenLevel != MENU_SCREEN_DARK;
  if (lit)
    powerMenuPanelBack();  // the panel out of the dark menu's sleep, the picture on it again, before it is lit
  gfx->setBrightness(menuScreenBrightness(displayBrightnessFull()));
  if (lit)
    powerMenuAwake();  // the touch and sound chips (both calls do nothing unless the dark menu rested)
}

// Dark and no key down: the board rests behind the menu (power.cpp).
void menuScreenRest() {
  powerMenuRest();
}

void menuServiceSerial(const uint16_t *canvas) {
  serviceSerial(canvas);
}

static bool pollTap(int *x, int *y) {
  static uint32_t last = 0;
  if (millis() - last < TAP_POLL_MS)
    return false;
  last = millis();
  return TOUCH_FEATURE && touchAvailable() && touchTapEvent(x, y);
}

static bool tapOutsidePanel(int ty) {
  return ty < MENU_SHEET_Y || ty > MENU_BOTTOM_EDGE;
}

// ---- game selection --------------------------------------------------------------------------------------------------------

// The games as TamaBoard's board_games describes them (the Smart and Pix apps show the same list from the same code): a family with
// two or more games is one row, opened like a folder.
static_assert(CARD_ROM_MAX == BOARD_ROMS_MAX, "the Smart and Pix apps list as many ROMs");
constexpr int MAX_ENTRIES = CARD_ROM_MAX + 3;  // the ROMs, the Smart, and the Pix app's two games
constexpr const char *PIX_GAME_KEY = "pxgame";  // the Pix app's note of which of its games it plays
static BoardGame *entries = nullptr;     // MAX_ENTRIES of them, in PSRAM (buildEntries)
static uint8_t entryGroup[MAX_ENTRIES];  // where each entry is listed: its card folder's view, else its family (boardGameView)
static int entryCount = 0;
static int16_t rows[MAX_ENTRIES];        // what the list shows now: an entry's index, or -view for a family's or folder's row (boardGamesView)
static int rowCount = 0;
static uint8_t openGroup = BOARD_GROUP_NONE;  // the family or card folder whose games are shown, or none: the top level

// The picture beside the rows of this list and of the border list, BOARD_PREVIEW_SIZE square, in PSRAM. It is read once the rows are on the
// panel, and given up when a key goes down: a key never waits for the card.
constexpr int PREVIEW_UNREAD = -2;
static uint16_t *previewImage = nullptr;
static int previewShown = PREVIEW_UNREAD;  // whose picture that is: a game's entry (-1: no game), a border's row
static bool previewOk = false;             // it has one
static bool previewStopped = false;        // a key went down while it was being read

static bool previewStop() {
  previewStopped = previewStopped || buttonsNow() || Serial.available();  // (the web page's commands and test keys are read by the list)
  return previewStopped;
}

static void previewForget() {
  previewShown = PREVIEW_UNREAD;
  previewOk = false;
}

static bool previewRoom() {
  if (!previewImage)
    previewImage = (uint16_t *)heap_caps_malloc(BOARD_PREVIEW_SIZE * BOARD_PREVIEW_SIZE * 2, MALLOC_CAP_SPIRAM);
  return previewImage != nullptr;
}

static void drawPreviewImage(uint16_t *canvas) {
  constexpr int S = BOARD_PREVIEW_SIZE;
  const uint16_t *image = previewImage;
#ifdef TAMA_BOARD_LCD154
  uiPicture(PREVIEW_X, PREVIEW_Y, S, S, [image](int x, int y) { return image[y * S + x]; });
#else
  for (int y = 0; y < S; y++) {
    if (PREVIEW_Y + y >= uiClipTop() && PREVIEW_Y + y < uiClipBottom())
      memcpy(canvas + (size_t)(PREVIEW_Y + y) * UI_W + PREVIEW_X, image + (size_t)y * S, S * 2);
  }
#endif
}

static bool isRunning(const BoardGame &e) {
  return e.app == BOARD_APP_TAMA && !strcmp(e.path, game.path);
}

static bool listFromSmart = false;  // the list was opened from the Smart app: that is the game being played
static bool listFromPix = false;    // ... or from the Pix app

// The row marked "playing" and selected when the list opens.
static bool isPlaying(const BoardGame &e) {
  if (listFromSmart)
    return e.app == BOARD_APP_SMART;
  if (listFromPix)
    return e.app == BOARD_APP_PIX && (e.version == BOARD_PIX_AS_LEFT || e.version == prefs.getUChar(PIX_GAME_KEY, 0));
  return isRunning(e);
}

// A group's row is "playing" when the game being played is in it (or in a folder inside it).
static bool rowIsPlaying(int row) {
  const int16_t r = rows[row];
  if (r >= 0)
    return isPlaying(entries[r]);
  for (int i = 0; i < entryCount; i++) {
    if (boardViewHolds((uint8_t)-r, entryGroup[i]) && isPlaying(entries[i]))
      return true;
  }
  return false;
}

static bool listCardSeen = true;  // the card was there when the list was made

static void buildEntries() {
  entryCount = 0;
  if (!entries)
    entries = (BoardGame *)heap_caps_calloc(MAX_ENTRIES, sizeof *entries, MALLOC_CAP_SPIRAM);
  if (!entries)
    return;
  for (int i = 0; i < cardRomCount && entryCount < CARD_ROM_MAX; i++) {
    const CardRom &r = cardRoms[i];
    boardGameFill(&entries[entryCount++], ROM_PROFILES[r.profile].title, r.path, r.group, r.build);
  }
  if (listCardSeen)  // (their ROMs are on the card as well: without one the list is empty)
    boardGamesAddApps(entries, &entryCount, MAX_ENTRIES, cardPixFiles);  // the Smart, and the Pix app's games, where installed
  boardGamesSort(entries, entryCount);  // each family's versions in their own order, not the card's
  for (int i = 0; i < entryCount; i++)
    entryGroup[i] = boardGameView(entries[i]);
  previewForget();  // the entries are new
}

// Shows the top level (BOARD_GROUP_NONE) or one group's games; returns the row to select: the playing one, else the first.
static int openView(uint8_t group) {
  openGroup = group;
  rowCount = boardGamesView(entryGroup, entryCount, group, rows, MAX_ENTRIES);
  for (int i = 0; i < rowCount; i++) {
    if (rowIsPlaying(i))
      return i;
  }
  return 0;
}

// The game whose picture a row shows: its own; for a family's or folder's row the one being played in it, else its first.
static int previewEntry(int row) {
  const int16_t r = rows[row];
  if (r >= 0)
    return r;
  int first = -1;
  for (int i = 0; i < entryCount; i++) {
    if (boardViewHolds((uint8_t)-r, entryGroup[i])) {
      if (isPlaying(entries[i]))
        return i;
      if (first < 0)
        first = i;
    }
  }
  return first;
}

// The running game's picture as it is now, scaled to the preview's size. False: its screen is blank.
static bool livePreview(uint16_t *out) {
  static uint16_t *live = nullptr;
  if (!live)
    live = (uint16_t *)heap_caps_malloc(GRAM_W * GRAM_H * 2, MALLOC_CAP_SPIRAM);
  int w = 0, h = 0;
  if (!live || !gameCopyPicture(live, &w, &h))
    return false;
  bool blank = true;
  for (int i = 1; i < w * h && blank; i++)
    blank = live[i] == live[0];
  for (int y = 0; y < BOARD_PREVIEW_SIZE; y++) {
    for (int x = 0; x < BOARD_PREVIEW_SIZE; x++)
      out[y * BOARD_PREVIEW_SIZE + x] = live[(y * h / BOARD_PREVIEW_SIZE) * w + x * w / BOARD_PREVIEW_SIZE];
  }
  return !blank;
}

// Reads the picture of the selected row's game: the running game's own screen, any other's as it last saved it on the card. False: a key went
// down first (the row's picture is still to be read).
static bool loadPreview(int selected) {
  const int e = rowCount ? previewEntry(selected) : -1;
  if (e == previewShown)
    return true;
  bool ok = false;
  if (e >= 0 && previewRoom()) {
    if (isRunning(entries[e]) && !listFromSmart && !listFromPix)
      ok = livePreview(previewImage);
    if (!ok && boardPreviewMaybe(entries[e])) {
      previewStopped = false;
      if (previewStop())
        return false;
      const bool mounted = SD.cardType() != CARD_NONE;  // the running game's card stays mounted; else it is mounted to look
      if (mounted || cardMount()) {
        previewForget();  // (half of it is another game's from here on)
        ok = boardPreviewLoad(entries[e], previewImage, previewStop);
        if (!mounted)
          cardUnmount();
        if (!ok && previewStopped)
          return false;
      }
    }
  }
  previewShown = e;
  previewOk = ok;
  return true;
}

// The same before the rows are drawn, where it needs no card: the game being played, or one with no picture yet. False: it is still to be read.
static bool loadPreviewAtOnce(int selected) {
  const int e = rowCount ? previewEntry(selected) : -1;
  return (e < 0 || isRunning(entries[e]) || !boardPreviewMaybe(entries[e])) && loadPreview(selected);
}

static void drawPreview(uint16_t *canvas) {
  constexpr int S = BOARD_PREVIEW_SIZE;
  if (previewOk) {
    drawPreviewImage(canvas);
  } else {  // never played here yet: an empty frame that says how it gets its picture
    uiStrokeRound(PREVIEW_X, PREVIEW_Y, S, S, MENU_BAR_RADIUS, 2, MENU_TRACK, 16);
    if (rowCount && previewShown != PREVIEW_UNREAD) {
      uiText(UI_FONT_SMALL, PREVIEW_X + 12, PREVIEW_Y + S - 42, "Play for a", MENU_QUIET);  // the owner's words, on two lines: the frame
      uiText(UI_FONT_SMALL, PREVIEW_X + 12, PREVIEW_Y + S - 20, "preview", MENU_QUIET);     // is 104 pixels wide inside, they are 140
    }
  }
  // Nothing under it (the owner, 24 November): the title and the row already say what it is, and the list opens on the game being
  // played.
}

static void drawGameList(uint16_t *canvas, int selected, int scroll, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawGameList(c, selected, scroll, full); });
  uiSetTarget(canvas);
  drawPanel(canvas, full);
  menuLookTitle(openGroup ? boardViewName(openGroup) : "Game selection");  // the name of the row that opens it
  menuLookScrollBar(SWITCH_ROW_TOP, SWITCH_VISIBLE_ROWS * SWITCH_ROW_H - 8, SWITCH_VISIBLE_ROWS, rowCount, scroll);
  drawPreview(canvas);
  for (int r = 0; r < SWITCH_VISIBLE_ROWS && scroll + r < rowCount; r++) {
    const int i = scroll + r;
    const bool folder = rows[i] < 0;
    char name[24], tag[20];  // a family or folder (it has its mark), or a game (boardGamesRowText)
    boardGamesRowText(entries, entryCount, rows[i], openGroup, name, sizeof name, tag, sizeof tag);
    if (folder || !strcmp(tag, entries[rows[i]].tag))  // the handheld: the title says it
      tag[0] = 0;
    menuLookGameRow(SWITCH_ROW_TOP + r * SWITCH_ROW_H, name, tag, folder, i == selected);
  }
  menuLookHints(rowCount ? MENU_CHOOSE_WORD : nullptr);
}

// No card the board can use, on both "no game" screens. A card that answers but whose files cannot be read (exFAT, a partition table
// that is not a Master Boot Record, a damaged file system) is not called missing: taking it out and putting it back comes first (a
// good card can fail to start once), then formatting it, which "Load files via USB" makes possible without a card reader (the owner,
// 9 December).
static void drawCardMissing() {
  if (cardFound() == CARD_FOUND_UNREADABLE)
    // (a Mac's Disk Utility calls FAT32 "MS-DOS (FAT)": named on every screen that asks for the format, the owner, 9 December)
    // The owner's text, 9 December; the screen with no game adds "Press B to open Load files via USB." (drawNoGame).
    menuLookEmpty("Can't read the microSD card", "Take it out and put it back in.", "If the error stays, format the card as",
                  "FAT32 on a PC or MS-DOS (FAT) on a Mac.");
  else
    menuLookEmpty("MicroSD card is required", "Put one in to add your ROMs.");
}

// No games at all: what is missing and what to do about it. It stays until the owner goes back (it was one line, gone after 1.8 s).
static void drawNoGames(uint16_t *canvas) {
  UiDrawScope again([](uint16_t *c) { drawNoGames(c); });
  uiSetTarget(canvas);
  drawPanel(canvas, true);
  menuLookTitle("Game selection");
  if (listCardSeen)
    menuLookEmpty("No ROMs found", "on the microSD card.", "Add them with the web app", "or Load files via USB.");  // one text on both screens, the tutorial's (the owner, 5 December)
  else
    drawCardMissing();
  menuLookHints(nullptr, false);
}

// The selection sits in the middle row whenever the list is long enough to scroll, so it never ends up against the bottom edge with
// nothing to show that the list goes on (the owner, 24 November).
static int scrollFor(int selected, int) {
  return menuLookScroll(selected, SWITCH_VISIBLE_ROWS, rowCount);
}

// Returns true with `request` filled in when a game was picked; false when backed out. Draws on the menu's canvas: a ROM
// full of downloads leaves too little PSRAM for a second one.
// While the card is scanned (the game list, the figures, the downloads): a bar, so a slow scan shows it is working. Only once
// the scan has taken LOADING_AFTER_MS: a quick one goes straight to its list.
constexpr uint32_t LOADING_AFTER_MS = 300, LOADING_EVERY_MS = 50;  // each update redraws and pushes only the bar's band (~8 ms)
constexpr int LOADING_BAND_TOP = MENU_LOADING_BAND_TOP, LOADING_BAND_BOTTOM = MENU_LOADING_BAND_BOTTOM;  // the bar and the count under it
static struct {
  uint16_t *canvas;
  const char *title, *line, *one, *many;
  bool panelKept, shown;
  uint32_t startMs, drawnMs;
  int expected;  // what the last scan of the same thing passed: how far along this one is (0: not known)
} loading;

void menuLoadingBegin(uint16_t *canvas, const char *title, const char *line, const char *one, const char *many, int expected,
                      bool panelShown) {
  loading = {canvas, title, line, one, many, panelShown, false, millis(), 0, expected};
}

bool menuLoadingEnd() {
  return loading.shown;
}

static void drawLoading(uint16_t *canvas, int seen, int found, uint32_t elapsedMs, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawLoading(c, seen, found, elapsedMs, full); });
  uiSetTarget(canvas);
  drawPanel(canvas, full);
  menuLookTitle(loading.title);
  char text[40] = "";
  if (loading.one && found > 0)  // no "0 ROMs found" while the card is still being started or waited for (the owner, 1 January: it stood there until all came at once)
    snprintf(text, sizeof text, "%d %s found", found, found == 1 ? loading.one : loading.many);
  menuLookLoading(loading.line, seen, loading.expected, elapsedMs, text);
}

void menuLoadingStep(int seen, int found) {
  const uint32_t ms = millis();
  if (ms - loading.startMs < LOADING_AFTER_MS || (loading.shown && ms - loading.drawnMs < LOADING_EVERY_MS))
    return;
  uint16_t *canvas = loading.canvas;
  const bool full = !loading.shown && !loading.panelKept;  // opened on its own: the panel is not on the screen yet
  if (loading.shown)
    uiClipRows(LOADING_BAND_TOP, LOADING_BAND_BOTTOM);  // the title and the line above stay as they are
  drawLoading(canvas, seen, found, ms - loading.startMs, full);
  if (loading.shown) {
    pushSheet(canvas, LOADING_BAND_TOP, LOADING_BAND_BOTTOM);
    uiClipRows(0, UI_H);
  } else if (full) {
    uiPush(canvas, 0, UI_H);
  } else {
    pushWithTitle(canvas);
  }
  loading.shown = true;
  loading.drawnMs = ms;
}

using DrawList = void (*)(uint16_t *canvas, int selected, int scroll, bool full);

// A part of a list again: rows [y0, y1) and columns [x0, x1) of it.
static void redrawList(DrawList draw, uint16_t *canvas, int selected, int scroll, int y0, int y1, int x0, int x1) {
  uiClipRows(y0, y1);
  draw(canvas, selected, scroll, false);
  pushSheet(canvas, y0, y1, x0, x1);
  uiClipRows(0, UI_H);
}

static void redrawListPicture(DrawList draw, uint16_t *canvas, int selected, int scroll) {
  redrawList(draw, canvas, selected, scroll, PREVIEW_Y, PREVIEW_Y + BOARD_PREVIEW_SIZE, MENU_SHEET_X, SWITCH_ROW_X);
}

// After a move from row `before`: the rows only, the two that change, or all of them when the list scrolls. The picture that is there stays.
static void redrawMoved(DrawList draw, uint16_t *canvas, int before, int scrollBefore, int selected, int scroll) {
  constexpr int RIGHT = MENU_SHEET_X + MENU_SHEET_W;
  if (scroll != scrollBefore) {
    redrawList(draw, canvas, selected, scroll, SWITCH_ROW_TOP, LIST_MOVE_BOTTOM, SWITCH_ROW_X, RIGHT);
    return;
  }
  RowsTogether rows(canvas, SWITCH_ROW_X, RIGHT);
  for (const int row : {selected, before}) {
    const int top = SWITCH_ROW_TOP + (row - scroll) * SWITCH_ROW_H;
    uiClipRows(top, top + SWITCH_ROW_H);
    draw(canvas, selected, scroll, false);
    rows.drawn(top, top + SWITCH_ROW_H);
  }
  uiClipRows(0, UI_H);
}

static void askFor(const BoardGame &e, SwitchRequest *request) {
  request->kind = e.app == BOARD_APP_SMART ? SWITCH_SMART : e.app == BOARD_APP_PIX ? SWITCH_PIX : (isRunning(e) ? SWITCH_RELOAD : SWITCH_ROM);
  boardAppRomChoose(e, prefs);
  if (e.app == BOARD_APP_PIX && e.version != BOARD_PIX_AS_LEFT)
    prefs.putUChar(PIX_GAME_KEY, e.version);  // which of its games the Pix app starts
  strlcpy(request->path, e.path, sizeof request->path);
}

bool menuPickSmartOrPix(SwitchRequest *request) {
  BoardGame apps[3];
  int count = 0;
  boardGamesAddApps(apps, &count, 3, cardPixFiles);
  int pick = 0;
  for (int i = 1; i < count; i++) {
    if (apps[0].app == BOARD_APP_PIX && apps[i].version == prefs.getUChar(PIX_GAME_KEY, 0))
      pick = i;  // two Pix: the one played last
  }
  if (count)
    askFor(apps[pick], request);
  return count > 0;
}

static bool runGameList(uint16_t *canvas, SwitchRequest *request, bool panelKept) {
  audioSilence();
  Serial.println("[swap] menu open");
  const uint32_t openedMs = millis();
  static int filesLastScan = 0, filesThisScan;
  menuLoadingBegin(canvas, "Game selection", "Looking for ROMs", "ROM", "ROMs", filesLastScan, panelKept);
  filesThisScan = 0;
  listCardSeen = cardScan([](int filesSeen, int romsFound) {
    filesThisScan = filesSeen;
    menuLoadingStep(filesSeen, romsFound);
  });
  if (filesThisScan)  // (none: the last scan's list still stood)
    filesLastScan = filesThisScan;
  const uint32_t scannedMs = millis();
  if (menuLoadingEnd() && !panelKept)
    panelKept = true;  // the loading screen put the panel up: the list goes on it
  buildEntries();

  bool picked = false;
  if (entryCount == 0) {
    openGroup = BOARD_GROUP_NONE;
    rowCount = 0;
    drawNoGames(canvas);
    uiPush(canvas, 0, UI_H);
    MenuKeys keys;
    menuKeysBegin(&keys);
    for (;;) {  // until the owner goes back (B does too: there is nothing else to do here)
      serviceSerial(canvas);
      int tx = 0, ty = 0;
      if ((menuKeysPoll(&keys) & (MENU_BACK | MENU_CHOOSE)) || (pollTap(&tx, &ty) && tapOutsidePanel(ty)))
        break;
      delay(6);
    }
  } else {
    int selected = openView(BOARD_GROUP_NONE);
    int scroll = scrollFor(selected, 0);
    MenuKeys keys;
    menuKeysBegin(&keys);
    bool pictureDue = !loadPreviewAtOnce(selected);
    if (panelKept) {  // opened from the menu: its panel is kept, only the title and rows change
      drawGameList(canvas, selected, scroll, false);
      pushWithTitle(canvas);
    } else {
      drawGameList(canvas, selected, scroll, true);
      uiPush(canvas, 0, UI_H);
    }
    Serial.printf("[swap] list shown in %u ms (card scan %u ms, %d games)\n", (unsigned)(millis() - openedMs),
                  (unsigned)(scannedMs - openedMs), entryCount);
    bool done = false;
    while (!done) {
      serviceSerial(canvas);
      const uint8_t events = menuKeysPoll(&keys);
      int tx = 0, ty = 0;
      const bool tapped = pollTap(&tx, &ty);
      if (pictureDue && !events && !tapped && loadPreview(selected)) {
        pictureDue = false;
        redrawListPicture(drawGameList, canvas, selected, scroll);
      }

      int next = menuStep(selected, events, rowCount);
      bool choose = (events & MENU_CHOOSE) != 0, back = (events & MENU_BACK) != 0;
      if (tapped) {
        const int row = ty >= SWITCH_ROW_TOP ? (ty - SWITCH_ROW_TOP) / SWITCH_ROW_H : -1;
        if (row >= 0 && row < SWITCH_VISIBLE_ROWS && scroll + row < rowCount && tx >= SWITCH_ROW_X && tx < SWITCH_ROW_X + SWITCH_ROW_W) {
          next = scroll + row;
          choose = true;
        } else if (tapOutsidePanel(ty)) {
          back = true;
        }
      }
      if (next != selected) {
        const int before = selected, scrollBefore = scroll;
        selected = next;
        scroll = scrollFor(selected, scroll);
        redrawMoved(drawGameList, canvas, before, scrollBefore, selected, scroll);
        pictureDue = true;
      }
      if (back && openGroup) {  // out of a group: back to where its row is (every game, or the card folder it is in), on that row
        const int16_t groupRow = -(int16_t)openGroup;
        selected = openView(boardViewParent(openGroup));
        for (int i = 0; i < rowCount; i++) {
          if (rows[i] == groupRow)
            selected = i;
        }
        scroll = scrollFor(selected, 0);
        pictureDue = !loadPreviewAtOnce(selected);
        drawGameList(canvas, selected, scroll, false);
        pushWithTitle(canvas);
        menuKeysBegin(&keys);  // C is still held
      } else if (back) {
        done = true;
      } else if (choose && rows[selected] < 0) {  // a group: its games
        Serial.printf("[swap] %s: %d games\n", boardViewName(-rows[selected]), boardGroupSize(entryGroup, entryCount, -rows[selected]));
        selected = openView((uint8_t)-rows[selected]);
        scroll = scrollFor(selected, 0);
        pictureDue = !loadPreviewAtOnce(selected);
        drawGameList(canvas, selected, scroll, false);
        pushWithTitle(canvas);
      } else if (choose) {
        const BoardGame &e = entries[rows[selected]];
        askFor(e, request);
        picked = done = true;
      }
      delay(6);
    }
  }
  openGroup = BOARD_GROUP_NONE;
  Serial.printf("[swap] menu closed, %s\n", picked ? "game picked" : "no choice");
  return picked;
}

// ---- settings --------------------------------------------------------------------------------------------------------------

// ---- Tama-Go: load a figure ----------------------------------------------------------------------------------------------------

static const char *menuNote = nullptr;  // a red line under the menu's rows (a list that could not open), until the next key
constexpr const char *NO_MEMORY_NOTE = "Not enough memory.";
static FigureEntry *figures = nullptr;  // FIGURE_LIST_MAX of them, in PSRAM from the first time the list opens
static int figureCount = 0;

static bool figureOnStage(int row) {  // row 0 is "No figure"
  const char *path = tamagoFigurePath();
  return row == 0 ? !path[0] : !strcmp(figures[row - 1].path, path);
}

static void drawFigureList(uint16_t *canvas, int selected, int scroll, const char *note, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawFigureList(c, selected, scroll, note, full); });
  const int total = figureCount + 1;
  uiSetTarget(canvas);
  drawPanel(canvas, full);
  menuLookTitle("Load figure");
  menuLookScrollBar(MENU_ROW_TOP, FIGURE_ROWS * MENU_LIST_ROW_H, FIGURE_ROWS, total, scroll);
  for (int r = 0; r < FIGURE_ROWS && scroll + r < total; r++) {
    const int i = scroll + r;
    const bool on = figureOnStage(i);
    menuLookRow(MENU_ROW_TOP + r * MENU_LIST_ROW_H, MENU_LIST_ROW_H, i == selected, i == 0 ? "No figure" : figures[i - 1].name,
                on ? "Loaded" : (i == 0 ? "" : figures[i - 1].tag), false, on);
  }
  if (note)
    menuLookHelp(note, nullptr, true);
  else if (!figureCount)  // nothing to pick yet: where figures come from
    menuLookHelp("No figures yet. They come from the", "figures folder on the microSD card.");
  menuLookHints("select");
}

// Returns true when the stage changed (the menu then closes so the game can react).
static bool runFigureList() {
  if (!figures)
    figures = (FigureEntry *)heap_caps_calloc(FIGURE_LIST_MAX, sizeof(FigureEntry), MALLOC_CAP_SPIRAM);
  uint16_t *canvas = figures ? uiCanvasAlloc() : nullptr;
  if (!canvas) {
    menuNote = NO_MEMORY_NOTE;
    return false;
  }
  static int filesLastScan = 0;
  const uint32_t openedMs = millis();
  menuLoadingBegin(canvas, "Load figure", "Looking for figures", "figure", "figures", filesLastScan, false);
  figureCount = tamagoListFigures(figures, FIGURE_LIST_MAX, [](int seen, int found) {
    filesLastScan = seen;
    menuLoadingStep(seen, found);
  });
  Serial.printf("[figure] menu open, %d figures on the card, %u ms\n", figureCount, (unsigned)(millis() - openedMs));

  int selected = 0;
  for (int i = 0; i <= figureCount; i++) {
    if (figureOnStage(i))
      selected = i;
  }
  const int total = figureCount + 1;
  int scroll = menuLookScroll(selected, FIGURE_ROWS, total);
  MenuKeys keys;
  menuKeysBegin(&keys);
  drawFigureList(canvas, selected, scroll, nullptr, true);
  uiPush(canvas, 0, UI_H);
  bool changed = false, done = false;
  while (!done) {
    serviceSerial(canvas);
    const uint8_t events = menuKeysPoll(&keys);
    int tx = 0, ty = 0;
    const bool tapped = pollTap(&tx, &ty);

    int next = menuStep(selected, events, total);
    bool choose = (events & MENU_CHOOSE) != 0, back = (events & MENU_BACK) != 0;
    if (tapped) {
      const int row = ty >= MENU_ROW_TOP ? (ty - MENU_ROW_TOP) / MENU_LIST_ROW_H : -1;
      if (row >= 0 && row < FIGURE_ROWS && scroll + row < total && tx >= MENU_BAR_X && tx < MENU_BAR_X + MENU_BAR_W) {
        next = scroll + row;
        choose = true;
      } else if (tapOutsidePanel(ty)) {
        back = true;
      }
    }
    if (next != selected) {
      selected = next;
      scroll = menuLookScroll(selected, FIGURE_ROWS, total);
      drawFigureList(canvas, selected, scroll, nullptr, false);
      pushPanel(canvas, false);
    }
    if (back) {
      done = true;
    } else if (choose) {
      if (selected == 0) {
        if (tamagoFigurePath()[0]) {
          tamagoRemoveFigure();
          changed = true;
        }
        done = true;
      } else if (tamagoInsertFigure(figures[selected - 1].path)) {
        changed = done = true;
      } else {
        drawFigureList(canvas, selected, scroll, "That file is not a figure.", false);
        pushPanel(canvas, false);
        delay(NOTE_SHOWN_MS);
        drawFigureList(canvas, selected, scroll, nullptr, false);
        pushPanel(canvas, false);
      }
    }
    delay(6);
  }
  uiCanvasFree(canvas);
  Serial.printf("[figure] menu closed, %s\n", changed ? "stage changed" : "no change");
  return changed;
}

// ---- Load files via USB: the card as a USB drive ---------------------------------------------------------------------------------
// The owner, 23 and 27 November: a row above Settings that opens the card on a PC as a folder, to copy games and downloads onto it.
// B saves the game and starts the drive (usbdrive.cpp); the screen follows what the cable and the PC do. It ends with C (or hold C), or
// 3 s after the PC ejects the drive: the USB port goes back to serial and the board restarts into the same game. The game is paused the
// whole time.
// The owner, 28 November: the same row in the Meets / On, Smart and Pix apps. Only this app has the drive, so those save their game and
// restart into this one (board_games.h): menuRunUsbFor shows these screens before any game is loaded, the drive already starting, and
// every way out restarts into the app that asked. In the Meets / On build of this file B on the first screen is that hand-over.
enum UsbScreen { USB_INTRO, USB_STARTING, USB_NO_CARD, USB_NO_APP, USB_CABLE, USB_WAITING, USB_CONNECTED, USB_EJECTED };
static bool usbForOtherApp = false;  // run for another app: its game is saved already

// The running drive serves a card whose files the board cannot read (usbdrive.h): the computer is there to format it.
static bool usbRawCard() {
#ifndef TAMA_APP_MEETS
  return usbDriveRaw();
#else
  return false;  // (the Tamagotchi app runs the drive)
#endif
}

static void drawUsbScreen(uint16_t *canvas, UsbScreen screen) {
  UiDrawScope again([=](uint16_t *c) { drawUsbScreen(c, screen); });
  uiSetTarget(canvas);
  drawPanel(canvas, true);
  menuLookTitle("Load files via USB");
  switch (screen) {
    case USB_INTRO:
      // A card the board cannot read (the owner, 9 December): the drive shows it to a computer all the same, and this screen says what
      // for, and that formatting takes everything off the card.
      if (cardFound() == CARD_FOUND_UNREADABLE)
        menuLookEmpty("Can't read the microSD card", "Plug the device into a computer", "and format the card as FAT32,",
                      "or MS-DOS (FAT) on a Mac.");
      else
        menuLookEmpty("Use the microSD card on a PC", "Plug the device into a computer to copy", "ROMs and DLC onto the microSD card.",
                      "The game pauses until you finish.");
      // What to do next, where the screens after it say "Hold C when you are done." (the owner, 5 December: without it nothing said
      // that B starts it, and one sat waiting for the device to do something)
      if (cardFound() == CARD_FOUND_UNREADABLE)
        menuLookHelp("Formatting erases the card.", "Press B to connect.");
      else
        menuLookHelp("Press B to connect.");
      menuLookHints(MENU_CHOOSE_WORD, false);
      break;
    case USB_STARTING:
      menuLookEmpty(usbForOtherApp ? "Starting..." : "Saving your game...", "");
      break;
    case USB_NO_CARD:
      menuLookEmpty("No microSD card found", "Put the microSD card in the device.");
      menuLookHints(MENU_CHOOSE_WORD, false);
      break;
    // Every screen that can be left has "hold: back" and its filling box, as every menu has (the owner, 30 November); a short press
    // of C does nothing here any more, so a drive in use is not ended by a brush of the key.
    case USB_NO_APP:
      menuLookEmpty("Not available", "The Tamagotchi app is not installed.");
      menuLookHints(nullptr, false);
      break;
    case USB_CABLE:
      menuLookEmpty("Plug in the USB cable", "Connect the device to your computer.");
      menuLookHelp("Hold C when you are done.");
      menuLookHints(nullptr, false);
      break;
    case USB_WAITING:
      menuLookEmpty("Waiting for the computer...", "The microSD card shows up as a drive.");
      menuLookHelp("Hold C when you are done.");
      menuLookHints(nullptr, false);
      break;
    case USB_CONNECTED:
      if (usbRawCard())
        menuLookEmpty("Connected", "Format the drive, then eject it:", "FAT32, or MS-DOS (FAT) on a Mac.", "Formatting erases the card.");
      else
        menuLookEmpty("Connected", "Copy your ROMs and DLC onto the drive,", "then eject it on the computer.");
      menuLookHelp("Hold C when you are done.");
      menuLookHints(nullptr, false);
      break;
    case USB_EJECTED:
      menuLookEmpty("Safe to unplug", usbRawCard() ? "The device restarts in a moment." : "Back to your game in a moment.");
      break;
  }
}

static void runUsbDrive(uint16_t *canvas) {
  UsbScreen screen = usbForOtherApp ? USB_STARTING : USB_INTRO, shown = screen;
  bool driving = false, startNow = usbForOtherApp;  // for another app: no first screen, it was chosen in that app's menu
  uint32_t checkedAt = 0, ejectedAt = 0;
  MenuKeys keys;
  menuKeysBegin(&keys);
  drawUsbScreen(canvas, screen);
  pushPanel(canvas, true);
  for (;;) {
    if (!driving)
      serviceSerial(canvas);  // (the serial port is the drive's once it runs)
    const uint8_t events = menuKeysPoll(&keys);
    int tx = 0, ty = 0;
    const bool tapped = pollTap(&tx, &ty);
    const bool quit = (events & MENU_BACK) || (tapped && tapOutsidePanel(ty));  // C held, as in every menu
    if (!driving) {
      if (quit) {
#ifndef TAMA_APP_MEETS
        if (usbForOtherApp)
          lifecycleDriveEnd("C before the drive started");  // back into the app that asked; does not return
#endif
        return;
      }
      if (startNow || (events & MENU_CHOOSE)) {
        startNow = false;
        screen = USB_STARTING;
        drawUsbScreen(canvas, screen);
        pushPanel(canvas, true);
        shown = screen;
#ifdef TAMA_APP_MEETS
        lifecycleDriveHandOver();  // saves and restarts into the Tamagotchi app; back here only when that app is missing
        screen = USB_NO_APP;
#else
        if (lifecycleDriveBegin()) {
          driving = true;
          powerMenuNoRest();  // this screen goes dark like any menu, but the PC has the card through the chip's USB port now
        }
        else
          screen = USB_NO_CARD;
#endif
      }
    } else {
#ifndef TAMA_APP_MEETS
      if (quit)
        lifecycleDriveEnd("C");  // does not return
      if (millis() - checkedAt > 300) {  // the power chip is asked a few times a second, not on every pass
        checkedAt = millis();
        const bool cable = usbDriveCablePlugged();
        screen = usbDriveEjected() ? USB_EJECTED : usbDriveHostSeen() ? USB_CONNECTED : cable ? USB_WAITING : USB_CABLE;
        // Done without C (the owner, 27 November: back to the game by itself): a few seconds after the PC ejected the drive. (Leaving when
        // the cable came out was tried and taken out the same day: it ended a session a second after the PC opened the drive.)
        if (screen == USB_EJECTED && !ejectedAt)
          ejectedAt = millis();
        if (ejectedAt && millis() - ejectedAt > 3000)
          lifecycleDriveEnd("ejected");  // does not return
      }
#endif
    }
    if (screen != shown) {
      shown = screen;
      drawUsbScreen(canvas, screen);
      pushPanel(canvas, true);
    }
    delay(6);
  }
}

#ifndef TAMA_APP_MEETS
void menuRunUsbFor(uint8_t from) {
  if (!lifecycleDriveFor(from)) {  // the app that asked is gone from the chip: this app starts as usual
    Serial.printf("[usb] the drive was asked for by app %u, which is not on the chip\n", (unsigned)from);
    return;
  }
  uint16_t *canvas = uiCanvasAlloc();
  if (!canvas)
    lifecycleDriveEnd("no memory for the screen");  // back into the app that asked
  Serial.printf("[usb] Load files via USB for the %s app\n",
                from == BOARD_USB_FROM_MEETS ? "Meets / On" : from == BOARD_USB_FROM_SMART ? "Smart" : "Pix");
  usbForOtherApp = true;
  runUsbDrive(canvas);  // every way out restarts the board
  lifecycleDriveEnd("left");
}
#endif

// The menu is short (the owner's layout, 19 November): Game selection, then the running game's own things (its pierces and
// downloads, figures, test mode: none for a game without any), then Settings, Power off and Back. Settings is a page of its own
// with the board's settings. It has no "Time" and no "Manually select time" any more (the owner, 24 November: every game keeps the
// time set in it, boardtime.cpp; "Manually select time" had been a page of its own, "Emulation settings").
enum SettingsRow {
  ROW_GAME,
  ROW_DOWNLOADS,  // P's (VDP pierces are among them), iD L, iD and 4U, from the card only
  ROW_FIGURE,     // Tama-Go only: the figure stage
  ROW_LCD_STYLE,  // the monochrome games only, for this game (mono_lcd.h): with the game's own rows, not under Settings (the owner, 20 December)
  ROW_USB,        // "Load files via USB": the card as a drive on a PC (above Settings: the owner, 27 November)
  ROW_SETTINGS,   // opens the settings page
  ROW_POWER_OFF,
  ROW_CLOSE,      // "Back": on with the game, as holding C does (the owner, 24 November: a row for it in every app's menu, the last one)
  // the settings rows (which page each is on: PAGE_ROWS)
  ROW_SCREEN,  // the toy's own screen sleep; the Tama-Go and first-generation games get the board's one-minute timer
  ROW_BRIGHTNESS,
  ROW_VOLUME,  // for every game (one setting for the board, as in the Smart and Pix apps)
  ROW_LANGUAGE,  // the Japanese classic games with English words only (e0c6_text.h): English or the game's own Japanese (the owner, 1 December)
  ROW_CPU_SPEED,  // the Angel only: the toy's processor at its own speed, or fast menus (the owner, 2 December)
  ROW_TOUCH_OFF,  // the 4U and 4U+ only: "Disable touch screen", no store point from a finger on the screen (the owner, 28 November)
  ROW_STRETCH,  // "Stretch to fit": the picture over the whole panel, no frame (display.h; the owner, 13 December)
  ROW_BATTERY_ICON,  // always on, auto hide (shown for 2 s as the screen comes on, and below 20%) or off (a warning at 5%) (battery_meter.h)
  ROW_BEZEL,
  ROW_BEZEL_LEVEL,
  ROW_BEZEL_SHARED,  // the border and its brightness for this game only, or one for every game
  ROW_MENU_COLOUR,   // the selection's colour in every app's menus (board_menu_look.h; the owner, 29 November)
  ROW_SHAKE_SHOT,    // shake twice for a screenshot, on or off (shake.h; the owner, 30 November); only on a board with the motion sensor
  ROW_DIRECTION,  // the screen's direction (the first-run setup's first step again)
  ROW_TOUCH_CAL,  // the touch calibration, under it (the owner, 30 November); only while the touch screen is in use (TOUCH_FEATURE)
  ROW_TUTORIAL,   // the short tour of the first start again (tutorial.h)
  ROW_BACK,
  // rows that open a page (the owner, 20 December: the game's own things on a page of their own, Settings in short pages)
  ROW_THIS_GAME,
  ROW_GROUP_SCREEN,
  ROW_GROUP_BORDER,
  ROW_GROUP_DEVICE,
  ROW_SHAKE_CAL,  // the tutorial's Shake page on its own (tutorialShakeRun); the Tutorial row is gone from the menu (the owner, 20 December)
  // Mods (board_mods.h; the owner, 25 December): Settings > Mods with a box to tick for each, and Ezgotchi's own row among the game's
  ROW_GROUP_MODS,
  ROW_MOD_PETTING,
  ROW_MOD_EZGOTCHI,
  ROW_MOD_REPLAY,
  ROW_EZGOTCHI,
  ROW_RESET,     // "Reset device". The classic games: the pet is erased and the game starts from a new egg (the owner, 31 December). The colour
                 // games: the toy's reset button, its own LOAD / RESET with its own last save, the way out of a game that hangs (1 January)
  ROW_CARD_MOD,  // a mod added by the player (card_mods.h); the next ones follow it
  ROW_COUNT = ROW_CARD_MOD + CARD_MODS_MAX
};
// The pages, and the rows on each in order: the menu (hold C), "Game specific settings", Settings, and Settings' four short pages.
enum MenuPage { PAGE_MAIN, PAGE_GAME, PAGE_SETTINGS, PAGE_SCREEN, PAGE_BORDER, PAGE_DEVICE, PAGE_MODS, PAGE_COUNT };
constexpr int PAGE_ROWS_MAX = 10;
static const int8_t PAGE_ROWS[PAGE_COUNT][PAGE_ROWS_MAX] = {
    {ROW_GAME, ROW_THIS_GAME, ROW_SETTINGS, ROW_USB, ROW_POWER_OFF, ROW_CLOSE, -1},
    {ROW_DOWNLOADS, ROW_FIGURE, ROW_LCD_STYLE, ROW_LANGUAGE, ROW_CPU_SPEED, ROW_TOUCH_OFF, ROW_EZGOTCHI, ROW_RESET, ROW_BACK, -1},
    {ROW_GROUP_SCREEN, ROW_GROUP_BORDER, ROW_GROUP_DEVICE, ROW_GROUP_MODS, ROW_BACK, -1},
    {ROW_BRIGHTNESS, ROW_SCREEN, ROW_VOLUME, ROW_STRETCH, ROW_BATTERY_ICON, ROW_DIRECTION, ROW_BACK, -1},
    {ROW_BEZEL, ROW_BEZEL_LEVEL, ROW_BEZEL_SHARED, ROW_BACK, -1},
    {ROW_MENU_COLOUR, ROW_SHAKE_SHOT, ROW_SHAKE_CAL, ROW_TOUCH_CAL, ROW_BACK, -1},
    {ROW_MOD_PETTING, ROW_MOD_EZGOTCHI, ROW_MOD_REPLAY, ROW_BACK, -1},
};
static const char *const PAGE_TITLES[PAGE_COUNT] = {nullptr, "Game settings", "Settings", "Screen & sound", "Border", "Device", "Mods"};
// Each page's way in: the page it is opened from (Back goes there), and the row that opens it (selected on the way back).
static const MenuPage PAGE_PARENT[PAGE_COUNT] = {PAGE_MAIN, PAGE_MAIN, PAGE_MAIN, PAGE_SETTINGS, PAGE_SETTINGS, PAGE_SETTINGS, PAGE_SETTINGS};
static const int PAGE_OPENED_BY[PAGE_COUNT] = {-1, ROW_THIS_GAME, ROW_SETTINGS, ROW_GROUP_SCREEN, ROW_GROUP_BORDER, ROW_GROUP_DEVICE, ROW_GROUP_MODS};
static MenuPage menuPage = PAGE_MAIN;
#define onSettingsPage (menuPage != PAGE_MAIN)
static int scrollTop = 0;  // the first row shown when the page has more rows than fit
static bool powerOffArmed = false;  // "Power off" was pressed once: B again does it
static bool resetArmed = false;     // the same for "Reset device"
static bool downloadsAvailable = false;  // looked up once each time the menu opens: it asks the card

// The mod a row of the Mods page switches, MOD_COUNT for every other row.
static BoardMod rowBoardMod(int row) {
  return row == ROW_MOD_PETTING ? MOD_TAP_TO_PET : row == ROW_MOD_EZGOTCHI ? MOD_EZGOTCHI : row == ROW_MOD_REPLAY ? MOD_REPLAY : MOD_COUNT;
}

// The rows of the page shown.
static int visibleRows[ROW_COUNT];
static int visibleCount = 0;
static bool rowShown(int r);
static int cardModCount = 0;  // looked up when the Mods page opens: it reads the files
static const CardMod *rowMod(int row) {
  return row >= ROW_CARD_MOD ? cardModAt(row - ROW_CARD_MOD) : nullptr;
}
// "Game specific settings" stands for the game's own rows: left out for a game with none, and a game with only one gets that row itself on the
// menu, not a page holding one row (the owner, 20 December). Not so Ezgotchi's: it is on that page in every game (the owner, 29 December).
static int gamePageRows(int *only) {
  int n = 0;
  for (int i = 0; i < PAGE_ROWS_MAX && PAGE_ROWS[PAGE_GAME][i] >= 0; i++)
    if (PAGE_ROWS[PAGE_GAME][i] != ROW_BACK && rowShown(PAGE_ROWS[PAGE_GAME][i])) {
      *only = PAGE_ROWS[PAGE_GAME][i];
      n++;
    }
  return n;
}
static void buildVisibleRows() {
  visibleCount = 0;
  for (int i = 0; i < PAGE_ROWS_MAX && PAGE_ROWS[menuPage][i] >= 0; i++) {
    const int r = PAGE_ROWS[menuPage][i];
    if (r == ROW_THIS_GAME) {
      int only = -1;
      const int n = gamePageRows(&only);
      if (n == 1 && only != ROW_EZGOTCHI && only != ROW_RESET)
        visibleRows[visibleCount++] = only;
      if (n < 2 && only != ROW_EZGOTCHI && only != ROW_RESET)  // (nor "Reset device": it is not a row for the menu itself)
        continue;
    }
    if (r == ROW_BACK && menuPage == PAGE_MODS)  // the player's own mods, after the two of the firmware
      for (int k = 0; k < cardModCount; k++)
        visibleRows[visibleCount++] = ROW_CARD_MOD + k;
    if (rowShown(r))
      visibleRows[visibleCount++] = r;
  }
}
static bool rowShown(int r) {
  {
    if (r == ROW_LCD_STYLE && (game.profile < 0 || !(game.isTamago || game.isE0c6) || (game.isTamago && tamagoIsUratama())))  // (the Uratama keeps its own look)
      return false;
    if (r == ROW_FIGURE && !(game.isTamago && tamagoHasFigures()))
      return false;
    if (r == ROW_DOWNLOADS && !downloadsAvailable)
      return false;
    if (r == ROW_TOUCH_OFF && !gameIs4U())
      return false;
    if (r == ROW_LANGUAGE && !(game.isE0c6 && e0c6HasEnglish()))
      return false;
    if (r == ROW_CPU_SPEED && !(game.isE0c6 && e0c6HasFastMenus()))
      return false;
    if (r == ROW_RESET && !(game.isE0c6 || (game.profile >= 0 && !game.isTamago && !game.isMeets)))
      return false;
    if (r == ROW_TOUCH_CAL && !TOUCH_FEATURE)
      return false;
    if ((r == ROW_SHAKE_SHOT || r == ROW_SHAKE_CAL) && !shakeAvailable())
      return false;
    if (r == ROW_MOD_PETTING && !(PETTING_FEATURE && touchAvailable()))
      return false;
    if (r == ROW_MOD_REPLAY && !replayAvailable())
      return false;
    if (r == ROW_EZGOTCHI && !boardEzgotchiShown())
      return false;
  }
  return true;
}

// Shows the settings page, or the menu again with "Settings" selected.
// Opens a page; going back, the row that opened the page left is selected.
static void openPage(MenuPage page, int *selected) {
  const MenuPage from = menuPage;
  const bool goingBack = page == PAGE_PARENT[from] && from != PAGE_MAIN;
  menuPage = page;
  if (page == PAGE_MODS)
    cardModCount = cardModsList();
  buildVisibleRows();
  scrollTop = 0;
  powerOffArmed = resetArmed = false;
  *selected = 0;
  for (int i = 0; i < visibleCount && goingBack; i++) {
    if (visibleRows[i] == PAGE_OPENED_BY[from])
      *selected = i;
  }
}

// The P's downloads hold its VDP pierces: the row says so.
static bool downloadsHavePierces() {
  return gameIsPs();
}

// The menu's own page has room for all its rows; the settings page shows MENU_LIST_ROWS and scrolls, the selection in the middle.
static int settingsRowH() {
  return visibleCount > 6 && menuPage != PAGE_MODS ? MENU_LIST_ROW_H : MENU_PAGE_ROW_H;  // the big rows on a page of six or fewer
}
static int shownRows() {
  if (menuPage == PAGE_MODS)
    return min(visibleCount, 5);  // two help lines stand under the rows
  return min(visibleCount, visibleCount > 6 ? MENU_LIST_ROWS : 6);
}
static void keepSelectionShown(int selected) {
  scrollTop = menuLookScroll(selected, shownRows(), visibleCount);
}

// The word over the B key: the same on every row (board_menu_look.h).
static const char *rowKeyWord(int) {
  return MENU_CHOOSE_WORD;
}

// The game's name as the game list gives it on a row of its own ("P's", "iD L 15th", "ON Fairy"), not its file's ("ps_en"): the
// owner, 24 November. A game the list knows by its file alone (a classic, a Meets build it has no name for) keeps that.
static const char *gameTitle() {
  static BoardGame named;
  static uint32_t namedHash = 0;
  static bool isNamed = false;
  if (game.profile < 0)
    return gameName();
  if (!isNamed || namedHash != game.hash) {
    const char *title = ROM_PROFILES[game.profile].title;
    uint32_t build = 0;  // which Meets or On it is: the word the card scan reads from the file, here from the loaded ROM
    if (game.isMeets && E && E->ovl[0])
      memcpy(&build, E->ovl[0] + BOARD_MEETS_BUILD_OFFSET, sizeof build);
    boardGameFill(&named, title, game.path, boardGameGroup(title, game.path, nullptr, build), build);
    namedHash = game.hash;
    isNamed = true;
  }
  return named.full[0] ? named.full : gameName();
}

// A help line of any length: on two lines when one is too short for it, `second` only when there is room left.
static void helpWrapped(const char *text, const char *second, bool warning = false) {
  constexpr int ROOM = MENU_RIGHT - MENU_LEFT;
  if (uiTextWidth(UI_FONT_SMALL, text) <= ROOM)
    return menuLookHelp(text, second, warning);
  char first[96], rest[96];
  strlcpy(first, text, sizeof first);
  for (char *space = strrchr(first, ' '); space; space = strrchr(first, ' ')) {
    *space = 0;
    if (uiTextWidth(UI_FONT_SMALL, first) <= ROOM)
      break;
  }
  const char *left = text + strlen(first);
  menuLookFit(UI_FONT_SMALL, *left == ' ' ? left + 1 : left, ROOM, rest, sizeof rest);
  char cut[96];  // (one long word)
  menuLookFit(UI_FONT_SMALL, first, ROOM, cut, sizeof cut);
  menuLookHelp(cut, rest, warning);
}

static void drawSettings(uint16_t *canvas, int selected, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawSettings(c, selected, full); });
  uiSetTarget(canvas);
  drawPanel(canvas, full);
#ifdef TAMA_BOARD_LCD154
  // The sheet covers the frame and its meter: the meter is here, on the game's menu page, and the game's name is cut to the room beside it.
  constexpr int BESIDE_METER = 230;
  char title[64];
  menuLookFit(UI_FONT_HEAD, onSettingsPage ? PAGE_TITLES[menuPage] : gameTitle(), onSettingsPage ? MENU_RIGHT - MENU_LEFT : BESIDE_METER, title, sizeof title);
  menuLookTitle(title);
  if (!onSettingsPage)
    batteryMeterDrawInMenu();
#else
  menuLookTitle(onSettingsPage ? PAGE_TITLES[menuPage] : gameTitle());  // the menu is the game's: its name is the title, and is said once
  // No frame round a stretched picture, or one that may be hidden (the Battery icon setting): the meter is here, on the game's menu page only, so
  // the level can always be looked up.
  if (!onSettingsPage && (displayStretch() || batteryIconMode() != BATTERY_ICON_ALWAYS))
    batteryMeterDrawInMenu();
#endif
  if (menuPage == PAGE_SETTINGS)
    menuLookTitleNote("V" TAMA_EMU32_VERSION);  // version.h: it follows every published build

  static const char *const LABELS[ROW_COUNT] = {
      "Game selection", "DLC", "Load figure", "LCD style", "Load files via USB", "Settings", "Power off", "Back",
      "Screen", "Brightness", "Volume", "Language", "Processor speed", "Disable touch screen", "Stretch to fit", "Battery icon", "Border", "Border brightness", "Border for", "Menu colour",
      "Shake screenshot", "Screen direction", "Touch calibration", "Tutorial", "Back",
      "Game specific settings", "Screen & sound", "Border", "Device", "Shake calibration",
      "Mods", MOD_NAMES[MOD_TAP_TO_PET], MOD_NAMES[MOD_EZGOTCHI], MOD_NAMES[MOD_REPLAY], EZGOTCHI_ROW, "Reset device"};
  keepSelectionShown(selected);
  const int rowH = settingsRowH();
  menuLookScrollBar(SETTINGS_ROW_TOP, shownRows() * rowH, shownRows(), visibleCount, scrollTop);
  for (int i = scrollTop; i < scrollTop + shownRows(); i++) {
    const int row = visibleRows[i];
    char value[24] = "";
    const char *label = row == ROW_DOWNLOADS && downloadsHavePierces() ? "Pierces & DLC" : LABELS[row] ? LABELS[row] : "";
    char modName[40];
    if (rowMod(row)) {  // short of its tick box
      menuLookFit(UI_FONT_BODY, rowMod(row)->name, MENU_RIGHT - MENU_LEFT - 36, modName, sizeof modName);
      label = modName;
    }
    switch (row) {
      case ROW_FIGURE: {
        const char *path = tamagoFigurePath();
        if (!path[0]) {
          snprintf(value, sizeof value, "None");
        } else {
          char figure[FIGURE_NAME_MAX];
          romLabelOf(path, figure, sizeof figure);
          snprintf(value, sizeof value, "%.20s", figure);
        }
        break;
      }
      case ROW_SCREEN:
        snprintf(value, sizeof value, "%s", gameSettings.screenMode == SCREEN_ALWAYS_ON ? "Always on" : "Timer");
        break;
      case ROW_LCD_STYLE:
        snprintf(value, sizeof value, "%s", MonoLcd::modes[MonoLcd::current.mode]);
        break;
      case ROW_BRIGHTNESS:
        snprintf(value, sizeof value, "%d%%", gameSettings.brightness * 20);
        break;
      case ROW_VOLUME:
        boardVolumeText(audioVolume(), value, sizeof value);
        break;
      case ROW_TOUCH_OFF:
        snprintf(value, sizeof value, "%s", gameSettings.touchOff ? "Yes" : "No");
        break;
      case ROW_LANGUAGE:
        snprintf(value, sizeof value, "%s", e0c6English() ? "English" : "Japanese");
        break;
      case ROW_CPU_SPEED:
        snprintf(value, sizeof value, "%s", e0c6FastMenus() ? "Fast menus" : "Original");  // the toy's own speed has one name in every app (the owner, 1 January; "Normal" before)
        break;
      case ROW_BEZEL:
        snprintf(value, sizeof value, "%s", bezelName());
        break;
      case ROW_BEZEL_LEVEL:
        snprintf(value, sizeof value, "%d%%", BEZEL_LEVELS[bezelLevel]);
        break;
      case ROW_BEZEL_SHARED:
        snprintf(value, sizeof value, "%s", gameBorderShared() ? "All games" : "This game");
        break;
      case ROW_MENU_COLOUR:
        snprintf(value, sizeof value, "%s", menuLookAccentName());
        break;
      case ROW_SHAKE_SHOT:
        snprintf(value, sizeof value, "%s", shakeEnabled() ? "On" : "Off");
        break;
      case ROW_STRETCH:
        snprintf(value, sizeof value, "%s", displayStretch() ? "On" : "Off");
        break;
      case ROW_BATTERY_ICON:
        snprintf(value, sizeof value, "%s", batteryIconModeName());
        break;
      case ROW_DIRECTION:
        snprintf(value, sizeof value, "%s", boardRotationFlipped() ? "Flipped" : "Normal");
        break;
      case ROW_EZGOTCHI:
        boardEzgotchiValue(value, sizeof value);
        break;
      case ROW_POWER_OFF:
        if (powerOffArmed)
          snprintf(value, sizeof value, "Press B again");
        break;
      case ROW_RESET:
        if (resetArmed)
          snprintf(value, sizeof value, "Press B again");
        break;
    }
    // (a long value, a figure's file name, is cut to the room right of the label: menuLookRow)
    menuLookRow(SETTINGS_ROW_TOP + (i - scrollTop) * rowH, rowH, i == selected, label, value, (row == ROW_POWER_OFF && powerOffArmed) || (row == ROW_RESET && resetArmed));
    if (rowBoardMod(row) != MOD_COUNT)
      menuLookTickBox(SETTINGS_ROW_TOP + (i - scrollTop) * rowH, rowH, i == selected, boardModOn(rowBoardMod(row)));
    if (rowMod(row))
      menuLookTickBox(SETTINGS_ROW_TOP + (i - scrollTop) * rowH, rowH, i == selected, rowMod(row)->on);
  }
  // Nothing under the rows: a row's name and value say what it is (the owner, 24 November: no describing lines); only a warning. The mods are
  // the exception: "with a description" (the owner, 25 December).
  if (menuNote)
    helpWrapped(menuNote, nullptr, true);
  else if (const BoardMod mod = rowBoardMod(visibleRows[selected]); mod != MOD_COUNT)
    menuLookHelp(MOD_LINES[mod][0], MOD_LINES[mod][1]);
  else if (const CardMod *m = rowMod(visibleRows[selected])) {
    char by[40] = "";
    if (m->author[0])
      snprintf(by, sizeof by, "By %s", m->author);
    if (cardModProblem(*m))
      helpWrapped(cardModProblem(*m), nullptr);
    else if (m->crashed)
      helpWrapped("Disabled after a crash.", by);
    else
      helpWrapped(m->about[0] ? m->about : by, m->about[0] ? by : nullptr);
  }
  menuLookHints(rowKeyWord(visibleRows[selected]));
}

// Changes the setting of a row; returns true when the frame behind the panel has to be redrawn (the bezel preview).
// ---- Border: a list like Game selection, with the selected border's picture (the owner, 26 November) -----------------------------
// "None", then the borders on the card (/borders/*.bdr, put there by the web app). The picture is the whole panel drawn small, the game's
// square dark in the middle, at the chosen border brightness.
static char (*borderNames)[BEZEL_CARD_NAME] = nullptr;  // BEZEL_CARD_MAX of them, in PSRAM from the first time the list opens
static int borderCount = 0;

// Makes the picture of the selected row (loadPreview's rules: false when a key went down before it was read).
static bool loadBorderPicture(int selected) {
  constexpr int S = BOARD_PREVIEW_SIZE;
  if (selected == previewShown)
    return true;
  previewStopped = false;
  const bool have = selected > 0 && bezelPeek(borderNames[selected - 1], previewStop);
  if (!have && previewStopped)
    return false;
  if (previewRoom()) {
    for (int y = 0; y < S; y++) {
      const int py = y * LCD_HEIGHT / S;
      for (int x = 0; x < S; x++) {
        const int px = x * LCD_WIDTH / S;
        const bool game = px >= LCD_X0 && px < LCD_X0 + LCD_PX && py >= LCD_Y0 && py < LCD_Y0 + LCD_PX;
        previewImage[y * S + x] = game ? 0x2104 : have ? bezelDim(bezelPeekPixel(px, py)) : 0;
      }
    }
  }
  previewShown = selected;
  previewOk = have;
  return true;
}

static void drawBorderPicture(uint16_t *canvas) {
  constexpr int S = BOARD_PREVIEW_SIZE;
  if (previewShown >= 0 && previewImage)
    drawPreviewImage(canvas);
  uiStrokeRound(PREVIEW_X, PREVIEW_Y, S, S, MENU_BAR_RADIUS, 2, MENU_TRACK, 16);
  if (previewShown >= 0 && !previewOk)
    uiText(UI_FONT_SMALL, PREVIEW_X + 12, PREVIEW_Y + S - 20, previewShown ? "Can't read" : "No border", MENU_QUIET);
}

static void drawBorderList(uint16_t *canvas, int selected, int scroll, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawBorderList(c, selected, scroll, full); });
  const int total = borderCount + 1;
  uiSetTarget(canvas);
  drawPanel(canvas, full);
  menuLookTitle("Border");
  menuLookScrollBar(SWITCH_ROW_TOP, SWITCH_VISIBLE_ROWS * SWITCH_ROW_H - 8, SWITCH_VISIBLE_ROWS, total, scroll);
  drawBorderPicture(canvas);
  for (int r = 0; r < SWITCH_VISIBLE_ROWS && scroll + r < total; r++) {
    const int i = scroll + r, top = SWITCH_ROW_TOP + r * SWITCH_ROW_H, baseline = menuLookBaseline(top, MENU_GAME_BAR_H);
    const bool on = i == selected;
    const char *name = i == 0 ? "None" : borderNames[i - 1];
    const bool inUse = i == 0 ? bezelTheme == 0 : (bezelTheme == BEZEL_CARD && !strcmp(name, bezelCardName()));
    const char *tag = inUse ? "In use" : "";
    if (on)
      menuLookBar(top, MENU_GAME_BAR_H, false, SWITCH_ROW_X, SWITCH_ROW_W);
    const int tagW = tag[0] ? uiTextWidth(UI_FONT_SMALL, tag) + 10 : 0;
    char cut[BEZEL_CARD_NAME + 4];
    menuLookFit(UI_FONT_BODY, name, MENU_RIGHT - MENU_GAME_TEXT_X - tagW, cut, sizeof cut);
    uiText(UI_FONT_BODY, MENU_GAME_TEXT_X, baseline, cut, on ? MENU_ON_ACCENT : MENU_TEXT);
    uiTextRight(UI_FONT_SMALL, MENU_RIGHT, baseline - 1, tag, on ? MENU_ON_ACCENT : MENU_QUIET);
  }
  menuLookHints(MENU_CHOOSE_WORD);
}

// Returns true when another border was chosen (it is saved: this game's, or every game's, as the Border for setting says).
static bool runBorderList(uint16_t *canvas) {
  if (!borderNames)
    borderNames = (char (*)[BEZEL_CARD_NAME])heap_caps_calloc(BEZEL_CARD_MAX, BEZEL_CARD_NAME, MALLOC_CAP_SPIRAM);
  borderCount = borderNames ? bezelCardList(borderNames, BEZEL_CARD_MAX) : 0;
  const int total = borderCount + 1;
  int selected = 0;
  for (int i = 0; i < borderCount; i++)
    if (bezelTheme == BEZEL_CARD && !strcmp(borderNames[i], bezelCardName()))
      selected = i + 1;
  int scroll = menuLookScroll(selected, SWITCH_VISIBLE_ROWS, total);
  MenuKeys keys;
  menuKeysBegin(&keys);
  previewForget();
  bool pictureDue = selected || !loadBorderPicture(0);
  drawBorderList(canvas, selected, scroll, false);
  pushWithTitle(canvas);
  Serial.printf("[settings] border list: %d on the card\n", borderCount);
  bool changed = false, done = false;
  while (!done) {
    serviceSerial(canvas);
    const uint8_t events = menuKeysPoll(&keys);
    int tx = 0, ty = 0;
    const bool tapped = pollTap(&tx, &ty);
    if (pictureDue && !events && !tapped && loadBorderPicture(selected)) {
      pictureDue = false;
      redrawListPicture(drawBorderList, canvas, selected, scroll);
    }
    int next = menuStep(selected, events, total);
    bool choose = (events & MENU_CHOOSE) != 0, back = (events & MENU_BACK) != 0;
    if (tapped) {
      const int row = ty >= SWITCH_ROW_TOP ? (ty - SWITCH_ROW_TOP) / SWITCH_ROW_H : -1;
      if (row >= 0 && row < SWITCH_VISIBLE_ROWS && scroll + row < total && tx >= SWITCH_ROW_X && tx < SWITCH_ROW_X + SWITCH_ROW_W) {
        next = scroll + row;
        choose = true;
      } else if (tapOutsidePanel(ty)) {
        back = true;
      }
    }
    if (next != selected) {
      const int before = selected, scrollBefore = scroll;
      selected = next;
      scroll = menuLookScroll(selected, SWITCH_VISIBLE_ROWS, total);
      redrawMoved(drawBorderList, canvas, before, scrollBefore, selected, scroll);
      pictureDue = true;
    }
    if (back) {
      done = true;
    } else if (choose) {
      const uint8_t before = bezelTheme;
      const String nameBefore = bezelCardName();
      if (selected == 0) {
        bezelTheme = 0;
      } else {
        if (!bezelLoadCard(borderNames[selected - 1])) {
          drawBorderList(canvas, selected, scroll, true);
          pushPanel(canvas, true);
          continue;  // not a border file: the picture already says so
        }
      }
      changed = bezelTheme != before || nameBefore != bezelCardName();
      bezelDirty = true;
      gameSaveBorder("bez", bezelTheme);
      gameSaveBorderName(bezelCardName());
      Serial.printf("[settings] border: %s\n", bezelName());
      done = true;
    }
    delay(6);
  }
  return changed;
}

// A preview of the paused game. Only Save commits the two choices, together, for this ROM.
constexpr int LCD_STYLE_TOP = 270, LCD_STYLE_ROWS = 3;

static void drawLcdStyle(uint16_t *canvas, MonoLcd::Style draft, int selected, bool failed) {
  UiDrawScope again([=](uint16_t *c) { drawLcdStyle(c, draft, selected, failed); });
  uiSetTarget(canvas);
  drawPanel(canvas, false);
  menuLookTitle("LCD style");
  menuLookTitleNote(failed ? "Save failed" : "This game");
  const TamagoGeometry geo = tamagoGeometry();  // (the Connection v3 is 32 x 30)
  const int w = game.isTamago ? geo.w : E0C6_W, h = game.isTamago ? geo.h : E0C6_H;
  const int scale = game.isTamago ? 5 : 9;
  const int left = (UI_W - w * scale) / 2, top = 108 + (156 - h * scale) / 2;
  if (top < uiClipBottom() && top + h * scale > uiClipTop()) {
    uint8_t picture[TAMAGO_W * TAMAGO_H];
    if (game.isTamago)
      tamagoPicture(picture);
    else
      e0c6Picture(picture);
    uint16_t palette[4];
    for (int i = 0; i < 4; ++i)
      palette[i] = tamagoColour(i, draft.theme);
    MonoLcd::tiles.prepare(draft, scale, palette, uiBlend);
    for (int y = 0; y < h * scale; ++y)
      if (top + y >= uiClipTop() && top + y < uiClipBottom())
        MonoLcd::tiles.row(canvas + (top + y) * UI_W + left, picture + y / scale * w, w, y % scale);
  }
  menuLookRow(LCD_STYLE_TOP, MENU_LIST_ROW_H, selected == 0, "Mode", MonoLcd::modes[draft.mode]);
  menuLookRow(LCD_STYLE_TOP + MENU_LIST_ROW_H, MENU_LIST_ROW_H, selected == 1, "Palette", MonoLcd::themes[draft.theme]);
  menuLookRow(LCD_STYLE_TOP + 2 * MENU_LIST_ROW_H, MENU_LIST_ROW_H, selected == 2, "Save");
  menuLookHints(selected == 2 ? "save" : "change");
}

static void runLcdStyle(uint16_t *canvas) {
  MonoLcd::Style draft = MonoLcd::current;
  MenuKeys keys;
  menuKeysBegin(&keys);
  int selected = 0;
  bool redraw = true, failed = false;
  for (;;) {
    if (redraw) {
      drawLcdStyle(canvas, draft, selected, failed);
      pushWithTitle(canvas);
      Serial.printf("[lcd-style] %s / %s, row %d\n", MonoLcd::modes[draft.mode], MonoLcd::themes[draft.theme], selected);
      redraw = false;
    }
    serviceSerial(canvas);
    const uint8_t events = menuKeysPoll(&keys);
    int next = menuStep(selected, events, LCD_STYLE_ROWS);
    bool choose = events & MENU_CHOOSE;
    if (events & MENU_BACK)
      return;
    int x, y;
    if (pollTap(&x, &y)) {
      if (tapOutsidePanel(y))
        return;
      if (x >= MENU_BAR_X && x < MENU_BAR_X + MENU_BAR_W && y >= LCD_STYLE_TOP &&
          y < LCD_STYLE_TOP + LCD_STYLE_ROWS * MENU_LIST_ROW_H) {
        next = (y - LCD_STYLE_TOP) / MENU_LIST_ROW_H;
        choose = true;
      }
    }
    redraw = choose || next != selected;
    selected = next;
    if (choose) {
      failed = false;
      if (selected == 0)
        draft.mode = (draft.mode + 1) % MonoLcd::ModeCount;
      else if (selected == 1)
        draft.theme = (draft.theme + 1) % MonoLcd::themeCount;
      else {
        if (draft.pack() == MonoLcd::current.pack())
          return;
        gameSaveSetting("lcd", draft.pack());
        if (gameLoadSetting("lcd", 255) == draft.pack()) {
          MonoLcd::current = draft;
          Serial.printf("[lcd-style] saved %u for %08x\n", draft.pack(), (unsigned)game.hash);
          return;
        }
        failed = true;
      }
    }
    delay(6);
  }
}

static void drawVolume(uint16_t *canvas) {
  UiDrawScope again([](uint16_t *c) { drawVolume(c); });
  uiSetTarget(canvas);
  drawPanel(canvas, false);
  char text[8];
  boardVolumeText(audioVolume(), text, sizeof text);
  menuLookVolume(audioVolume(), text);
}
static void runVolume(uint16_t *canvas) {
  MenuKeys keys;
  menuKeysBegin(&keys);
  drawVolume(canvas);
  pushWithTitle(canvas);
  for (;;) {
    serviceSerial(canvas);
    const uint8_t events = menuKeysPoll(&keys);
    int x, y;
    if ((events & (MENU_BACK | MENU_UP)) || (pollTap(&x, &y) && tapOutsidePanel(y)))
      return;
    const int steps = menuVolumeStep(audioVolume(), events);
    if (steps != audioVolume()) {
      audioSetVolume(steps);
      uiClipRows(MENU_VOLUME_ROWS_TOP, MENU_VOLUME_ROWS_BOTTOM);
      drawVolume(canvas);
      pushSheet(canvas, MENU_VOLUME_ROWS_TOP, MENU_VOLUME_ROWS_BOTTOM);
      uiClipRows(0, UI_H);
    }
    delay(6);
  }
}

static bool changeSetting(int row) {
  switch (row) {
    case ROW_SCREEN:
      gameSettings.screenMode = gameSettings.screenMode ? SCREEN_TIMER : SCREEN_ALWAYS_ON;
      E->stay_awake = gameSettings.screenMode == SCREEN_ALWAYS_ON;
      gameSaveSetting("scr", gameSettings.screenMode);
      Serial.printf("[settings] screen: %s\n", gameSettings.screenMode ? "always on" : "timer (default)");
      return false;
    case ROW_BRIGHTNESS:
      gameSettings.brightness =
          gameSettings.brightness >= BRIGHTNESS_MAX ? BRIGHTNESS_MIN : gameSettings.brightness + 1;
      gfx->setBrightness(displayBrightnessFull());
      gameSaveSetting("brt", gameSettings.brightness);
      Serial.printf("[settings] brightness: %d%%\n", gameSettings.brightness * 20);
      return false;
    case ROW_LANGUAGE:
      e0c6SetEnglish(!e0c6English());
      return true;  // the game behind the sheet shows the other words now
    case ROW_CPU_SPEED:
      e0c6SetFastMenus(!e0c6FastMenus());
      return false;
    case ROW_TOUCH_OFF:
      gameSettings.touchOff = gameSettings.touchOff ? 0 : 1;
      gameSaveSetting("tch", gameSettings.touchOff);
      Serial.printf("[settings] touch screen: %s\n", gameSettings.touchOff ? "disabled" : "on (default)");
      return false;
    case ROW_BEZEL_LEVEL:
      bezelLevel = (uint8_t)((bezelLevel + 1) % BEZEL_LEVEL_COUNT);
      bezelDirty = true;
      gameSaveBorder("bzl", bezelLevel);
      Serial.printf("[settings] border brightness: %d%%\n", BEZEL_LEVELS[bezelLevel]);
      return true;
    case ROW_BEZEL_SHARED:
      gameSetBorderShared(!gameBorderShared());
      Serial.printf("[settings] border for: %s\n", gameBorderShared() ? "all games" : "this game");
      return false;
    case ROW_MENU_COLOUR:
      menuLookSetAccent((menuAccentIndex + 1) % MENU_ACCENT_COUNT);
      prefs.putUChar(MENU_ACCENT_KEY, menuAccentIndex);
      Serial.printf("[settings] menu colour: %s\n", menuLookAccentName());
      return true;  // everything in the new colour
    case ROW_STRETCH:
      displaySetStretch(!displayStretch());
      Serial.printf("[settings] stretch to fit: %s\n", displayStretch() ? "on" : "off");
      return false;
    case ROW_BATTERY_ICON:
      batteryIconNextMode();
      Serial.printf("[settings] battery icon: %s\n", batteryIconModeName());
      return false;
    case ROW_MOD_PETTING:
    case ROW_MOD_EZGOTCHI:
    case ROW_MOD_REPLAY: {
      const BoardMod mod = rowBoardMod(row);
      boardModSet(mod, !boardModOn(mod));
      return false;
    }
    case ROW_EZGOTCHI:
      menuNote = boardEzgotchiGive();
      return false;
    case ROW_SHAKE_SHOT:
      shakeSetEnabled(!shakeEnabled());
      Serial.printf("[settings] shake screenshot: %s\n", shakeEnabled() ? "on" : "off");
      return false;
    default:
      return false;
  }
}

// A key that moves the selection or changes a value: only the row left and the row selected are drawn and pushed, and the foot when the
// red line there comes or goes.
// The whole strip took 70 ms a press (25 ms drawing, 44 ms pushing 316 rows), and the menu felt laggy (the owner, 19 November).
static void redrawChangedRows(uint16_t *canvas, int before, int selected, bool foot) {
  const int bands[3][2] = {
      {SETTINGS_ROW_TOP + (selected - scrollTop) * settingsRowH(), SETTINGS_ROW_TOP + (selected - scrollTop + 1) * settingsRowH()},
      {SETTINGS_ROW_TOP + (before - scrollTop) * settingsRowH(), SETTINGS_ROW_TOP + (before - scrollTop + 1) * settingsRowH()},
      {MENU_FOOT_TOP, MENU_KEPT_BOTTOM},
  };
  RowsTogether rows(canvas);
  for (int k = 0; k < 3; k++) {
    if ((k == 1 && selected == before) || (k == 2 && !foot))
      continue;
    uiClipRows(bands[k][0], bands[k][1]);
    drawSettings(canvas, selected, false);
    rows.drawn(bands[k][0], bands[k][1]);
  }
  uiClipRows(0, UI_H);
}

bool menuRunGameList(SwitchRequest *request, bool openedFromSmart, bool openedFromPix) {
  uint16_t *canvas = uiCanvasAlloc();
  if (!canvas)
    return false;
  listFromSmart = openedFromSmart;
  listFromPix = openedFromPix && !openedFromSmart;
  const bool picked = runGameList(canvas, request, false);
  listFromSmart = listFromPix = false;
  menuScreenWake();  // (a game list left without a key: not dark over the game)
  uiCanvasFree(canvas);
  return picked;
}

// Leaving the Mods page with other mods switched on than the game has in it: it starts again with them, saved first. Does not come back then.
static void leaveMods() {
  if (menuPage == PAGE_MODS && cardModsRestartWanted())
    cardModsRestart();
}

bool menuRun(SwitchRequest *request) {
  menuTimingFrom();
  uint16_t *canvas = uiCanvasAlloc();
  if (!canvas)
    return false;
  audioSilence();
  powerOffArmed = resetArmed = false;
  menuNote = nullptr;
  const char *noteShown = nullptr;  // as on the panel
  downloadsAvailable = dlcAvailable();  // before the rows are chosen: the Downloads row needs it
  menuPage = PAGE_MAIN;
  buildVisibleRows();
  scrollTop = 0;
  Serial.printf("[settings] menu open, PSRAM free %u, largest block %u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));

  int selected = 0, shownSelected = 0;  // the row selected on the panel as last pushed
  bool done = false, picked = false, redrawAll = false, newTitle = false;
  const uint8_t screenModeBefore = gameSettings.screenMode;
  MenuKeys keys;
  menuKeysBegin(&keys);  // the opening key may still be held
  uint32_t modsNews = boardModsNews();
  powerWakePanel();  // opened over serial while the screen timer had the panel asleep
  drawSettings(canvas, selected, true);
  displayHideMenuPush(true);  // the sheet appears whole over the game, not wiped down it
  uiPush(canvas, 0, UI_H);
  displayHideMenuPush(false);
  while (!done) {
    serviceSerial(canvas);
    const uint8_t events = menuKeysPoll(&keys);
    int tx = 0, ty = 0;
    const bool tapped = pollTap(&tx, &ty);

    bool change = (events & MENU_CHOOSE) != 0, back = (events & MENU_BACK) != 0, redraw = false;
    if (boardModsNews() != modsNews) {  // the web page switched a mod: the rows again
      modsNews = boardModsNews();
      const int row = visibleRows[selected];
      buildVisibleRows();
      selected = 0;
      for (int i = 0; i < visibleCount; i++) {
        if (visibleRows[i] == row)
          selected = i;
      }
      redraw = newTitle = true;
    }
    if (events & (MENU_DOWN | MENU_UP)) {
      selected = menuStep(selected, events, visibleCount);
      redraw = true;
      powerOffArmed = resetArmed = false;
      menuNote = nullptr;
    }
    if (tapped) {
      if (ty >= SETTINGS_ROW_TOP && ty < SETTINGS_ROW_TOP + settingsRowH() * shownRows() && tx >= MENU_BAR_X && tx < MENU_BAR_X + MENU_BAR_W) {
        selected = scrollTop + (ty - SETTINGS_ROW_TOP) / settingsRowH();
        change = redraw = true;
      } else if (tapOutsidePanel(ty)) {
        back = true;
      }
    }
    if (change) {
      const int row = visibleRows[selected];
      menuNote = nullptr;
      if (row != ROW_RESET)
        resetArmed = false;  // (another row was tapped)
      if (row == ROW_FIGURE) {
        if (runFigureList())
          done = true;  // the game goes on with the figure on the stage
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (row == ROW_USB) {
        runUsbDrive(canvas);  // backing out returns here (finishing restarts the board)
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (row == ROW_CLOSE) {
        back = true;  // the menu's own Back: closes it
      } else if (row == ROW_BACK) {
        leaveMods();
        openPage(PAGE_PARENT[menuPage], &selected);
        newTitle = true;
      } else if (row == ROW_SETTINGS || row == ROW_THIS_GAME || row == ROW_GROUP_SCREEN || row == ROW_GROUP_BORDER || row == ROW_GROUP_DEVICE ||
                 row == ROW_GROUP_MODS) {
        for (int pg = 0; pg < PAGE_COUNT; pg++)
          if (PAGE_OPENED_BY[pg] == row)
            openPage((MenuPage)pg, &selected);
        newTitle = true;
      } else if (row == ROW_GAME) {
        picked = runGameList(canvas, request, true);  // backing out of the list returns here
        if (picked && request->kind == SWITCH_RELOAD) {
          // The game being played, picked again: back to it as it was. This used to restart it from its reset and drop its saved game
          // (the snapshot, a classic's or Tama-Go's .sav) with no question, and the list opens on that row, so one B press did it
          // (the owner, 22 November: "fix the game reloading").
          Serial.println("[swap] the running game picked: back to it");
          picked = false;
          done = true;
        } else if (picked) {
          done = true;
        }
        menuKeysBegin(&keys);
        newTitle = true;  // the list was on the sheet
      } else if (row == ROW_POWER_OFF) {
        if (!powerOffArmed)
          powerOffArmed = true;  // the first press asks, the second switches off
        else
          lifecyclePowerOff();
      } else if (row == ROW_RESET) {
        if (!resetArmed) {
          resetArmed = true;
          menuNote = game.isE0c6 ? "This erases your Tamagotchi." : "This goes back to the game's own last save.";
        } else if (!game.isE0c6) {
          Serial.println("[settings] reset device: the toy's reset button");
          lifecycleResetButton();
        } else {
          Serial.println("[settings] reset device: the saved game goes, the game starts again");
          request->kind = SWITCH_RELOAD;
          strlcpy(request->path, game.path, sizeof request->path);
          picked = done = true;
        }
      } else if (row == ROW_VOLUME) {
        runVolume(canvas);
        menuKeysBegin(&keys);
        newTitle = true;
      } else if (row == ROW_LCD_STYLE) {
        runLcdStyle(canvas);
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (row == ROW_BEZEL) {
        runBorderList(canvas);  // backing out returns here
        menuKeysBegin(&keys);
        redrawAll = true;  // the border preview behind the panel may have changed
      } else if (row == ROW_DOWNLOADS) {
        if (!dlcMenuRun(canvas))  // backing out returns here
          menuNote = NO_MEMORY_NOTE;  // (it could not open: until 5 December the key press simply did nothing)
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (row == ROW_SHAKE_CAL) {
        tutorialShakeRun(canvas);
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (row == ROW_DIRECTION || row == ROW_TOUCH_CAL || row == ROW_TUTORIAL) {
        if (row == ROW_DIRECTION)
          setupDirectionRun(canvas);  // takes over the panel
        else if (row == ROW_TOUCH_CAL)
          calibrationRun(canvas);
        else
          tutorialRun(canvas);
        buttonsReloadRotation();
        bezelDirty = true;
        menuKeysBegin(&keys);
        redrawAll = true;
      } else if (rowMod(row)) {
        menuNote = cardModSwitch(row - ROW_CARD_MOD, !rowMod(row)->on);
        if (!menuNote && cardModsRestartWanted())
          menuNote = "The game restarts when you leave this page.";
      } else if (changeSetting(row)) {
        redrawAll = true;  // the bezel preview behind the panel changed
      }
      modsNews = boardModsNews();  // (its own changes are drawn with the row)
      redraw = true;
    }
    if (back && onSettingsPage) {  // back from a page goes to the page it was opened from, not out of the menu
      leaveMods();
      openPage(PAGE_PARENT[menuPage], &selected);
      back = false;
      redraw = newTitle = true;
    }
    if (redraw) {
      const int scrollBefore = scrollTop;
      keepSelectionShown(selected);
      if (redrawAll) {
        drawSettings(canvas, selected, true);
        pushPanel(canvas, true);
      } else if (newTitle) {  // another page
        drawSettings(canvas, selected, false);
        pushWithTitle(canvas);
      } else if (scrollTop != scrollBefore) {
        drawSettings(canvas, selected, false);
        pushPanel(canvas, false);
      } else {
        redrawChangedRows(canvas, shownSelected, selected, menuNote != noteShown || menuPage == PAGE_MODS);
      }
      shownSelected = selected;
      noteShown = menuNote;
      redrawAll = newTitle = false;
    }
    if (back) {
      done = true;
    }
    delay(6);
  }
  uiCanvasFree(canvas);
  // The screen was set to "always on" while the handheld was asleep: wake it.
  if (gameSettings.screenMode == SCREEN_ALWAYS_ON && screenModeBefore == SCREEN_TIMER &&
      !(E->lcd.sleep_out && E->lcd.disp_on)) {
    buttonsInject(KEY_C, SERIAL_KEY_MS);
  }
  menuScreenWake();  // (closed without a key, over serial: the game is not left dark)
  Serial.println("[settings] menu closed");
  return picked;
}

constexpr uint32_t LOOK_AGAIN_MS = 4000;  // how often the card is looked at while there is no game

static void drawNoGame(uint16_t *canvas, bool cardReadable) {
  UiDrawScope again([=](uint16_t *c) { drawNoGame(c, cardReadable); });
  uiSetTarget(canvas);
  drawPanel(canvas, true);
  menuLookTitle("Game selection");
  if (cardReadable && cardRomCount)  // there are games: loadRom waits a moment for the PC, which may be adding more (31 December: it said "No ROMs found")
    menuLookEmpty("ROMs found", "A game starts in a moment.");
  else if (cardReadable)
    menuLookEmpty("No ROMs found", "on the microSD card.", "Add them with the web app", "or Load files via USB.");  // one text on both screens, the tutorial's (the owner, 5 December)
  else
    drawCardMissing();
  // A card that cannot be read: B goes straight to "Load files via USB", the way to format it without a card reader (the owner,
  // 9 December); the menu is behind a held C, as "back" is on every menu screen.
  if (!cardReadable && cardFound() == CARD_FOUND_UNREADABLE) {
    if (cardCheckText()[0]) {  // the card test build: which step of the card's start failed, for the tester to send
      static char check[80];
      snprintf(check, sizeof check, "Check: %s", cardCheckText());
      menuLookHelp(check, cardCheckMoreText());  // (both help lines: B still opens Load files via USB, as its key hint says)
    } else {
      menuLookHelp("Press B to open Load files via USB.");
    }
    uiTextCentered(UI_FONT_SMALL, MENU_KEY_B_X, MENU_HINT_Y, "open", MENU_QUIET);
    uiTextCentered(UI_FONT_SMALL, MENU_KEY_C_X, MENU_HINT_Y, "hold: menu", MENU_QUIET);
  } else {
    uiTextCentered(UI_FONT_SMALL, MENU_KEY_B_X, MENU_HINT_Y, "menu", MENU_QUIET);
  }
}

// B on the "no game" screen of a card that cannot be read. Backing out of the USB screens returns; a drive that started ends in a restart.
static void runUsbFromNoGame() {
  uint16_t *canvas = uiCanvasAlloc();
  if (!canvas)
    return;
  usbForOtherApp = false;
  Serial.println("[launcher] no game, a card that cannot be read: B opens Load files via USB");
  runUsbDrive(canvas);
  uiCanvasFree(canvas);
}

bool menuRunNoGame(SwitchRequest *request, bool cardReadable) {
  static int shown = -1;  // what is on the panel: drawn again only when it changes
  static bool keysReady = false;
  static MenuKeys keys;
  if (!keysReady) {
    menuKeysBegin(&keys);
    keysReady = true;
  }
  listCardSeen = cardReadable;
  const int state = cardReadable ? (cardRomCount ? 3 : 1) : cardFound() == CARD_FOUND_UNREADABLE ? 2 : 0;  // four texts (drawNoGame, drawCardMissing)
  auto show = [&]() {
    uint16_t *canvas = uiCanvasAlloc();
    if (canvas) {
      boardLoadingForget();
      drawNoGame(canvas, cardReadable);
      uiPush(canvas, 0, UI_H);
      uiCanvasFree(canvas);
      shown = state;
      Serial.printf("[launcher] no game: %s\n", state == 3 ? "ROMs found, one starts soon" : state == 1 ? "no ROM on the card" : state == 2 ? "a card that cannot be read" : "no card");
    }
  };
  if (shown != state)
    show();
  const uint32_t t0 = millis();
  while (millis() - t0 < LOOK_AGAIN_MS) {
    consolePollWhileWaitingForRom();
    const uint8_t events = menuKeysPoll(&keys);
    if (powerMenuPictureLost())  // the panel slept behind the dark screen, and this screen keeps no canvas to push again
      show();
    if (state == 2 && (events & MENU_CHOOSE)) {
      runUsbFromNoGame();
      shown = -1;  // (the USB screens were on the panel)
      keysReady = false;
      return false;
    }
    if (events & (MENU_CHOOSE | MENU_BACK)) {
      const bool picked = menuRun(request);
      shown = -1;
      keysReady = false;
      return picked && request->kind != SWITCH_RELOAD;
    }
    delay(6);
  }
  return false;
}

constexpr uint32_t HOLD_TO_OPEN_MS = MENU_OPEN_HOLD_MS;  // 1.5 s (board_menu.h)

void menuLoadLook() {
  menuLookSetAccent(prefs.getUChar(MENU_ACCENT_KEY, 0));
}

bool menuCheckHold() {
  static uint32_t heldSince = 0;
  if ((buttonsHeld() & (KEY_A | KEY_B | KEY_C)) != KEY_C) {
    heldSince = 0;
    return false;
  }
  if (!heldSince) {
    heldSince = millis();
    return false;
  }
  if (millis() - heldSince <= HOLD_TO_OPEN_MS)
    return false;
  heldSince = 0;
  SwitchRequest request;
  if (menuRun(&request))
    lifecycleSwitch(request);  // does not return
  lifecycleResume();
  return true;
}
