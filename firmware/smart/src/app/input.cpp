#include "input.h"

#include <TamaBoard.h>
#include <board_replay.h>

#include "../core/smart_if.h"
#include "motion.h"
#include "screen.h"

constexpr unsigned ZONE_BOTTOM_RIGHT = 1, ZONE_TOP_RIGHT = 2, ZONE_TOP_LEFT = 4, ZONE_BOTTOM_LEFT = 8;
constexpr uint32_t KEY_BOUNCE_MS = 40;      // C up for less than this: the same press still
constexpr uint32_t WAKE_ONCE_MS = 1000;    // A or C wakes the game once in this long: a second press of the button would already do something
constexpr uint32_t TOUCH_RELEASE_MS = 50;   // a touch ends when the chip has reported none for this long
constexpr uint32_t SIMULATED_TRACE_MS = 400;  // what the game sees is printed until this long after a simulated press

// What a finger may do before it is known what it is doing.
constexpr int STILL_PX = 8, HELD_PX = 12;  // moved less than this after STILL_MS, HOLD_MS: not on its way to being a swipe
constexpr int STROKE_PX = 40;       // moved this far (3 mm): a swipe, wherever on the picture it started
constexpr uint32_t STILL_MS = 100;  // a finger that has not moved by now will not swipe: a tap, though it is still down
constexpr uint32_t HOLD_MS = 250;   // ... and by now it is held: the game sees the zone under it until it lets go
constexpr uint32_t DRAG_MS = 1000;  // a slow drag that never gets as far as a swipe becomes a hold too
constexpr int TAPS_WAITING = 4;     // taps the game has not seen yet: with more than these a finger is faster than the game, which must not go on tapping when it stops
constexpr int STROKES_WAITING = 1;  // ... and strokes of a finger that rubs
constexpr int JUMP_PX = 150, JUMP_PX_PER_MS = 12;  // further and faster than a finger moves: another finger is down and the first has lifted

static volatile unsigned currentMask = 0, injectedMask = 0, simulatedKeys = 0;
static volatile uint32_t injectedUntilMs = 0, simulatedKeysUntilMs = 0, simulatedTouchUntilMs = 0;
static volatile uint32_t swipeStartMs = 0, swipeMs = 0;
static volatile int simulatedX = 0, simulatedY = 0, swipeX0 = 0, swipeY0 = 0, swipeX1 = 0, swipeY1 = 0;
static volatile bool keyA = false, keyB = false, keyC = false;
static bool keysSwapped = true;

void inputBegin() {
#ifdef TAMA_BOARD_LCD154
  keysSwapped = boardRotationFlipped();  // in order along the edge the default way up
#else
  keysSwapped = !boardRotationFlipped();
#endif
}

static bool menuTapped = false;
static int menuTapX = 0, menuTapY = 0;
bool inputMenuTap(int *x, int *y) {
  const bool tapped = menuTapped;
  menuTapped = false;
  *x = menuTapX;
  *y = menuTapY;
  return tapped;
}

bool inputKeyDown() {
  const RawKeys keys = inputKeys();
  return keys.a || keys.b || keys.c;
}

void inputInject(unsigned mask, uint32_t ms) {
  injectedMask = mask;
  injectedUntilMs = millis() + ms;
}

void inputSimulateKeys(unsigned keys, uint32_t ms) {
  simulatedKeys = keys;
  simulatedKeysUntilMs = millis() + ms;
}

void inputSimulateTouch(int x, int y, uint32_t ms) {
  simulatedX = x;
  simulatedY = y;
  simulatedTouchUntilMs = millis() + ms;
}

void inputSimulateSwipe(int x0, int y0, int x1, int y1, uint32_t ms) {
  swipeX0 = x0;
  swipeY0 = y0;
  swipeX1 = x1;
  swipeY1 = y1;
  swipeMs = ms;
  swipeStartMs = millis();
  simulatedTouchUntilMs = swipeStartMs + ms;
}

unsigned inputMask() {
  return currentMask;
}
RawKeys inputKeys() {
  const uint8_t serial = menuSerialKeys();  // keys sent over serial for testing (TamaBoard's board_menu.h): the menus only
  RawKeys keys;
  keys.a = keyA || (serial & MENU_KEY_A);
  keys.b = keyB || (serial & MENU_KEY_B);
  keys.c = keyC || (serial & MENU_KEY_C);
  return keys;
}

// The game's screen is off: asleep, or on its way there or back.
static bool gameDark() {
  return sm_sleeping() || (sm_peek(0x494) & 0xffff) == 0x9000;
}

// B is the game's button, in the middle as on the toy: it is pressed the moment B goes down, once, however long B stays down (sm_button).
// Held for 1.5 s, B opens the menu (C does too, as in the other apps), and from then on the game sees no keys. A press that began in the
// menu stays the menu's.
static void pressButton(bool b, uint32_t now) {
  static bool wasDown = false;
  static uint32_t lastDown = 0;
  if (b && !wasDown && now - lastDown >= KEY_BOUNCE_MS && !screenMenuOpen()) {
    sm_button();
    if (now < simulatedKeysUntilMs)
      Serial.println("[input] button");
  }
  wasDown = b;
  if (b)
    lastDown = now;
}

// A tap as the game is shown it, in the order it reads its touch (once a step, 29 ms or less): the zone, then the zone with the word that this is
// a tap, then no touch. The first is left out when the game has seen the finger already. Taps wait their turn, so none is lost however
// quick they are or how close together.
static void playTap(unsigned zone) {
  const uint8_t reads[] = {(uint8_t)(zone | SM_TOUCH_NEW), (uint8_t)(zone | SM_TOUCH_TAP), 0};
  if (sm_touch_left() <= TAPS_WAITING * (int)sizeof reads)
    sm_touch_play(reads, sizeof reads);
}

// A and C are the bottom left and right corners of the touch screen to the game, and a key is never a swipe: it is a tap from the moment it
// goes down. A press that began in the menu or opened it stays the menu's, as B's does. With the game's screen off the press only wakes it.
struct ZoneKey {
  const unsigned zone;
  bool wasDown = false, ignore = false;
  uint32_t downSince = 0;
  unsigned step(bool down, uint32_t now) {
    if (down && !wasDown) {
      ignore = screenMenuOpen();
      downSince = now;
      if (!ignore && gameDark()) {
        ignore = true;
        static uint32_t wokenAt = 0;  // of both keys
        if (!wokenAt || now - wokenAt >= WAKE_ONCE_MS) {
          wokenAt = now | 1;
          sm_button();
        }
      }
    } else if (!down && wasDown && !ignore && !screenMenuOpen()) {
      playTap(zone);
    }
    if (screenMenuOpen())
      ignore = true;  // held until the menu came up: letting go there is no tap
    wasDown = down;
    if (!down || ignore)
      return 0;
    return zone | SM_TOUCH_TAP | (now - downSince >= HOLD_MS ? SM_TOUCH_HOLD : 0);
  }
};

static unsigned zoneOf(bool right, bool bottom) {
  return right ? (bottom ? ZONE_BOTTOM_RIGHT : ZONE_TOP_RIGHT) : (bottom ? ZONE_BOTTOM_LEFT : ZONE_TOP_LEFT);
}
static unsigned zoneAt(int x, int y) {
  return zoneOf(x >= LCD_WIDTH / 2, y >= LCD_HEIGHT / 2);
}

// The finger. The game only knows zones, and tells a tap from a swipe by waiting: its menu icons open when a zone has been held for 12
// steps, a swipe is a zone and then the one beside it. Here the finger itself is seen, every 10 ms, so what it does is known much sooner
// and the game is told (smart_touch.h). It sees the zone from the moment the finger comes down.
struct Finger {
  enum State { Up, Deciding, Holding, Stroking, Ignored } state = Up;
  int x0 = 0, y0 = 0;                // where it came down; stroking: the furthest it has got the way it is going
  int lastX = 0, lastY = 0;
  uint32_t downSince = 0, lastReport = 0;
  bool right = false, bottom = false;  // stroking: the side it is on (and going to), and ...
  bool across = false;                 // ... whether the last stroke went across or up / down

  void down(int x, int y, uint32_t now) {
    x0 = x;
    y0 = y;
    downSince = now;
    state = screenInPicture(x, y) && !screenMenuOpen() ? Deciding : Ignored;  // touches that start on the frame round the picture don't count
    if (screenMenuOpen()) {
      menuTapped = true;
      menuTapX = x;
      menuTapY = y;
    }
  }
  void up() {
    if (state == Deciding && !screenMenuOpen())
      playTap(zoneAt(x0, y0));
    state = Up;
  }
  bool jumped(int x, int y, uint32_t now) const {
    const int far = max(abs(x - lastX), abs(y - lastY));
    return far >= JUMP_PX && far >= JUMP_PX_PER_MS * (int)(now - lastReport);
  }

  // The way the finger went is what counts, not where: the game wants a swipe to cross from one side of the picture to the other, so it is
  // shown the side it came from and then the side it went to. The finger that turns back or round a corner makes another stroke, and
  // the game sees a rub or a circle; where it looks for neither, the core leaves those out.
  void stroke(int x, int y) {
    const int dx = x - x0, dy = y - y0;
    const bool first = state != Stroking;
    across = abs(dx) > abs(dy);
    if (first) {
      right = x0 >= LCD_WIDTH / 2;
      bottom = y0 >= LCD_HEIGHT / 2;
    }
    x0 = x;
    y0 = y;
    state = Stroking;
    bool &side = across ? right : bottom;
    const bool to = (across ? dx : dy) > 0;
    if (!first && side == to)
      return;  // still going the same way
    side = !to;
    const uint8_t from = (uint8_t)(zoneOf(right, bottom) | SM_TOUCH_NEW);
    side = to;
    const uint8_t more = first ? 0 : SM_TOUCH_MORE, zone = (uint8_t)zoneOf(right, bottom);
    const uint8_t reads[] = {(uint8_t)(from | more), (uint8_t)(zone | more), (uint8_t)(zone | more), more};
    if (first || sm_touch_left() <= STROKES_WAITING * (int)sizeof reads)
      sm_touch_play(reads, sizeof reads);
  }

  // What the game sees of it now, when nothing is waiting to be played.
  unsigned step(bool touched, bool fresh, int x, int y, uint32_t now) {
    if (state != Up && (!touched || (fresh && jumped(x, y, now))))
      up();
    if (!touched)
      return 0;
    if (state == Up)
      down(x, y, now);
    lastX = x;
    lastY = y;
    if (fresh)
      lastReport = now;
    if (state == Stroking && (across ? (x > x0) == right : (y > y0) == bottom)) {  // still going the same way: a turn counts from where it turns
      x0 = x;
      y0 = y;
    }
    if (state == Deciding || state == Stroking) {
      const int moved = max(abs(x - x0), abs(y - y0));
      if (moved >= STROKE_PX)
        stroke(x, y);
      else if (state == Deciding && now - downSince >= (moved < HELD_PX ? HOLD_MS : DRAG_MS))
        state = Holding;
      else if (state == Deciding)
        return zoneAt(x0, y0) | (moved < STILL_PX && now - downSince >= STILL_MS ? SM_TOUCH_TAP : 0);
    }
    return state == Holding && screenInPicture(x, y) ? zoneAt(x, y) | SM_TOUCH_TAP | SM_TOUCH_HOLD : 0;
  }
};

void inputPoll(bool touch) {
  const uint32_t now = millis();
  RawKeys keys = boardReadKeys();
  if (keysSwapped) {
    const bool a = keys.a;
    keys.a = keys.c;
    keys.c = a;
  }
  if (now < simulatedKeysUntilMs) {
    keys.a |= (simulatedKeys & INPUT_KEY_A) != 0;
    keys.b |= (simulatedKeys & INPUT_KEY_B) != 0;
    keys.c |= (simulatedKeys & INPUT_KEY_C) != 0;
  }
  keyA = keys.a;
  keyB = keys.b;
  keyC = keys.c;
  pressButton(keys.b, now);
  unsigned mask = 0;
  static ZoneKey gameA = {ZONE_BOTTOM_LEFT}, gameC = {ZONE_BOTTOM_RIGHT};
  mask |= gameA.step(keys.a, now) | gameC.step(keys.c, now);
  static int x = 0, y = 0;  // kept: the touch chip reports "no touch" between its reports, and a held finger must not flicker
  static uint32_t touchedAtMs = 0;
  static bool touchedOnce = false;
  bool fresh = touch && touchRead(&x, &y);
  if (fresh) {
    touchedAtMs = now;
    touchedOnce = true;
  }
  bool touched = touchedOnce && now - touchedAtMs < TOUCH_RELEASE_MS;
  int tx = x, ty = y;
  if (now < simulatedTouchUntilMs) {
    if (swipeMs) {
      const int done = (int)(now - swipeStartMs), total = (int)swipeMs;
      tx = swipeX0 + (swipeX1 - swipeX0) * done / total;
      ty = swipeY0 + (swipeY1 - swipeY0) * done / total;
    } else {
      tx = simulatedX;
      ty = simulatedY;
    }
    touched = fresh = true;
  } else {
    swipeMs = 0;
  }
  if (boardReplayRecording() && !screenMenuOpen())
    boardReplayFinger(touched, tx, ty, now);  // a circle backwards; the game sees the first of its strokes, as it always leaves out the rest of a circle
  else
    boardReplayNoFinger();
  static Finger finger;
  mask |= finger.step(touched, fresh, tx, ty, now);
  if (now < injectedUntilMs)
    mask |= injectedMask;
  if (mask != currentMask && now < max(simulatedKeysUntilMs, simulatedTouchUntilMs) + SIMULATED_TRACE_MS)
    Serial.printf("[input] game sees %02x\n", mask);
  currentMask = mask;
  motionPoll();
}
