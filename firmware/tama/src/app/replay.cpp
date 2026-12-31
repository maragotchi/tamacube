#include "replay.h"

#include <Arduino.h>
#include <board_mods.h>
#include <board_replay.h>
#include <board_touch.h>
#include <replay_core.h>

#include "app.h"
#include "bezel.h"
#include "buttons.h"
#include "display.h"
#include "e0c6.h"
#include "game.h"
#include "layout.h"
#include "mono_lcd.h"
#include "shake.h"
#include "tamago.h"
#include "ui.h"

static_assert(PANEL_W == REPLAY_GAME_SIDE && PANEL_H == REPLAY_GAME_SIDE && LCD_PX == REPLAY_SIDE, "the picture the mod knows");

static bool isLcdGame() {
  return game.isTamago || game.isE0c6;
}
static int pictureCells() {
  if (game.isE0c6)
    return E0C6_W * E0C6_H + E0C6_ICONS;
  if (game.isTamago) {
    const TamagoGeometry g = tamagoGeometry();
    return g.w * g.h + TAMAGO_ICONS;
  }
  return PANEL_W * PANEL_H;
}

static uint16_t panelColour(uint16_t c) {
  return lcdToPanelColour(c, E->lcd.inverted, (E->lcd.madctl & 0x08) != 0);
}

// As renderTamago and renderE0c6 have it (display.cpp).
static void lcdLook(ReplayLcd &l) {
  uint16_t shade[4];
  for (int s = 0; s < 4; s++)
    l.colours[s] = shade[s] = tamagoColour(s);
  l.colours[4] = uiBlend(shade[0], shade[1], 3);
  for (int s = 0; s < 4; s++) {
    const uint16_t c = s ? shade[s] : uiBlend(shade[0], shade[1], 4);
    l.colours[5 + 3 * s] = uiBlend(shade[0], c, 5);
    l.colours[6 + 3 * s] = uiBlend(shade[0], c, 11);
    l.colours[7 + 3 * s] = c;
  }
  if (game.isTamago) {
    const TamagoGeometry g = tamagoGeometry();
    l.w = g.w, l.h = g.h, l.dot = g.scale;
    l.icons = TAMAGO_ICONS, l.perRow = TAMAGO_ICONS_PER_ROW;
    l.iconLeft = TAMAGO_ICON_LEFT, l.iconPitch = TAMAGO_ICON_PITCH, l.iconTop = g.iconTop, l.iconBottom = g.iconBottom;
    l.iconRow = tamagoIconRow;
    l.gap = 2;
    if (const uint16_t *face = tamagoFace())  // the Uratama
      l.useFace(face, uiBlend);
  } else {
    l.w = E0C6_W, l.h = E0C6_H, l.dot = E0C6_SCALE;
    l.icons = E0C6_ICONS, l.perRow = E0C6_ICONS_PER_ROW;
    l.iconLeft = E0C6_ICON_LEFT, l.iconPitch = E0C6_ICON_PITCH, l.iconTop = E0C6_ICON_TOP, l.iconBottom = E0C6_ICON_BOTTOM;
    l.iconRow = e0c6IconRow;
    l.gap = 3;
  }
  const uint8_t mode = MonoLcd::current.mode;
  l.look = mode == MonoLcd::Soft ? ReplayLcd::SOFT : mode == MonoLcd::Clean ? ReplayLcd::CLEAN : ReplayLcd::LINES;
  MonoLcd::Tiles soft;
  soft.prepare(MonoLcd::current, l.dot, shade, uiBlend);
  for (int s = 0; s < 4; s++) {
    l.colours[17 + s] = soft.edge[16 * s];
    l.colours[21 + s] = soft.corner[16 * s];
  }
}

static int openFile(File *file, char *path, size_t size) {
  char name[SHOT_PATH_BYTES];
  const bool ok = shotOpen(file, name, "gif");
  strlcpy(path, name, size);
  return ok ? 1 : -1;
}

// As much memory as makes twenty seconds of most games, and never the last of it: a screenshot, a download and the petting scene take theirs when
// they are used (the menus: uiCanvasAlloc).
static void begin() {
  const size_t lcdRing = 64 * 1024;
  BoardReplayGame now = {};
  now.cells = pictureCells();
  now.most = isLcdGame() ? lcdRing : 640 * 1024;
  now.least = isLcdGame() ? lcdRing : 96 * 1024;
  now.leaveFree = 650 * 1024;
  now.colour = panelColour;
  now.look = isLcdGame() ? lcdLook : nullptr;
  now.flash = [] {
    if (!displayStretch() || boardReplaySaving())  // stretched the picture itself flashes: once, when the GIF is on the card
      bezelFlash();
  };
  now.open = openFile;
  now.openAside = true;
  boardReplayBegin(now);
}

// ---- the finger ----------------------------------------------------------------------------------------------------------------------------
// The touch chip sleeps in most games. While the mod is on it is awake with the screen. Others wake it and put it to sleep for themselves
// (petting.cpp, tamago.cpp, meets.cpp, e0c6.cpp, storepoint.cpp): whatever they do, it is woken again here when it sleeps and is wanted, and
// left to them when it is not.
static bool woken = false;  // here

static void fingerStep(uint32_t ms, bool wanted) {
  constexpr uint32_t CHIP_WAKE_MS = 150, IDLE_POLL_MS = 40, DOWN_POLL_MS = 16;
  static bool down = false, wasScanning = false;
  static uint32_t readyAt = 0, lastPoll = 0;
  if (!wanted) {
    if (woken && touchScanning() && !panelOn())  // (switched off with the screen lit: it goes to sleep with the screen)
      touchSleep();
    if (!panelOn())
      woken = false;
    boardReplayNoFinger();
    down = wasScanning = false;
    return;
  }
  if (!touchScanning()) {
    touchWake();
    woken = true;
  }
  if (!wasScanning) {  // it, or somebody else just before, woke it: a reset pulse, and it answers a moment later
    wasScanning = true;
    readyAt = ms + CHIP_WAKE_MS;
  }
  if ((int32_t)(ms - readyAt) < 0 || ms - lastPoll < (down ? DOWN_POLL_MS : IDLE_POLL_MS))
    return;
  lastPoll = ms;
  int x = 0, y = 0;
  down = touchRead(&x, &y);  // the panel's own places: a circle is a circle stretched or not
  if (boardReplayFinger(down, x, y, ms))
    buttonsNoteActivity();  // the screen stays lit as after a key
}

bool replayAvailable() {
  return touchAvailable() && (game.profile >= 0 || game.isMeets);
}

void replayStep(uint32_t ms) {
  if (boardReplaySaving())
    boardReplayWriteStep();
  const bool on = boardModOn(MOD_REPLAY) && replayAvailable();
  if (!on && !boardReplayRecording() && !woken)  // the usual case: nothing at all
    return;
  const bool seen = on && panelOn() && !displayWebSession();
  if (seen && !boardReplayRecording() && !boardReplaySaving())
    begin();
  boardReplayStep(on, seen);
  fingerStep(ms, seen);
}
