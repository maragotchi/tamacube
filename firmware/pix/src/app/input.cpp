#include "input.h"

#include <board_replay.h>

#include "core.h"
#include "screen.h"
#include "shake.h"

constexpr uint32_t TOUCH_RELEASE_MS = 50;  // a touch ends when the chip has reported none for this long (it reports "none" between reports)
constexpr uint32_t ICON_TAP_MS = 700;      // a finger longer than this on the toy's little camera was not a tap
// A kept C: the toy takes none in the first moment of a view (in the machine on the PC never, for OUTSIDE), so it is pressed a little later,
// and again until the view is left. A C that comes in that first moment is kept too.
constexpr uint32_t KEPT_WAIT_MS = 200, KEPT_TURN_MS = 500, KEPT_GIVE_UP_MS = 3000;
constexpr uint32_t SAVING_MS = 25000;      // saving a photo takes 9 s: longer than this it is something else, and C goes to the toy as it is

static volatile unsigned currentMask = 0;
static volatile bool keyA = false, keyB = false, keyC = false;
static bool keysSwapped = true;

void inputBegin() {
#ifdef TAMA_BOARD_LCD154
  keysSwapped = boardRotationFlipped();  // in order along the edge the default way up
#else
  keysSwapped = !boardRotationFlipped();
#endif
}

unsigned inputMask() {
  return currentMask;
}

static volatile unsigned downNow = 0;
static volatile uint8_t presses[3];
unsigned inputDown() {
  return downNow;
}
uint8_t inputPresses(int button) {
  return presses[button];
}

static volatile bool sliding = false;
bool inputSliding() {
  return sliding;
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

static volatile unsigned simulatedButtons = 0;
static volatile uint32_t simulatedButtonsUntilMs = 0, simulatedTouchUntilMs = 0;
static volatile int simulatedX = 0, simulatedY = 0;
void inputSimulateButtons(unsigned mask, uint32_t ms) {
  simulatedButtons = mask;
  simulatedButtonsUntilMs = millis() + ms;
}
void inputSimulateTouch(int x, int y, uint32_t ms) {
  simulatedX = x;
  simulatedY = y;
  simulatedTouchUntilMs = millis() + ms;
}

// ---- the shutter ---------------------------------------------------------------------------------------------------------------------------
static volatile int photoNow = PIX_PHOTO_NO;
static volatile bool backKept = false;

void inputSetPhoto(int photo) {
  photoNow = photo;
}
static bool shutterOnB(int photo) {
  return photo == PIX_PHOTO_VIEW || photo == PIX_PHOTO_FIRST;
}
PhotoKeys inputPhotoKeys() {
  const int photo = photoNow;
  const bool view = photo == PIX_PHOTO_VIEW || photo == PIX_PHOTO_BUSY;
  return {view || photo == PIX_PHOTO_FIRST, view};
}
bool inputBackKept() {
  return backKept;
}

static volatile int colourTap = -1;
int inputTakeColourTap() {
  const int tap = colourTap;
  if (tap >= 0)
    colourTap = -1;
  return tap;
}

RawKeys inputKeys() {
  const uint8_t serial = menuSerialKeys();  // keys sent over serial for testing (TamaBoard's board_menu.h): the menus only
  RawKeys keys;
  keys.a = keyA || (serial & MENU_KEY_A);
  keys.b = keyB || (serial & MENU_KEY_B);
  keys.c = keyC || (serial & MENU_KEY_C);
  return keys;
}

int inputZoneAt(int x) {
  return x < LCD_WIDTH / 3 ? PIX_KEY_A : x < LCD_WIDTH * 2 / 3 ? PIX_KEY_B : PIX_KEY_C;
}

// The touch chip scans at full rate whenever it is awake, so it sleeps while the toy is switched off (the keys wake the toy, the
// glass does not: the owner's choice, 15 November). Its wake-up is a reset: it answers again about 150 ms later.
constexpr uint32_t TOUCH_WAKE_MS = 200;
static bool touchOff = false, touchWoke = false;
static uint32_t touchWokeMs = 0;

void inputTouchOn(bool on) {
  if (on != touchOff)
    return;
  touchOff = !on;
  if (on) {
    touchWake();
    touchWokeMs = millis();
    touchWoke = true;
  } else {
    touchSleep();
  }
  Serial.printf("[input] touch chip %s\n", on ? "awake" : "asleep");
}

static volatile uint32_t polls = 0;
uint32_t inputPolls() {
  return polls;
}

// One of the toy's buttons: down from the moment it goes down, and up no sooner than INPUT_TAP_MS later. A press that began while the
// menu was open stays the menu's: the toy never sees it, nor its release.
struct Hold {
  bool wasDown = false, ignore = false;
  uint32_t downSince = 0;
  bool step(bool down, uint32_t now) {
    if (down && !wasDown) {
      downSince = now;
      ignore = screenMenuOpen();
    }
    wasDown = down;
    if (ignore)
      return false;
    return down || now - downSince < INPUT_TAP_MS;
  }
  void cut(uint32_t now) {  // no tail after this press: up as soon as it is no longer down
    downSince = now - INPUT_TAP_MS;
  }
};

// A finger drawn across the glass, as the toy gets it: every zone on its way, in order, one at a time, each for SLIDE_STEP_MS at least.
// The toy's slide (cooking's stirring, the arcade's Coffee Cup) counts only if each pad is down for three of its frames, and a quick
// flick is over before that: none that crossed the glass in under 80 ms counted (tools/pix/t_touch.py), and one can even pass the middle
// zone between two of the touch chip's reports. A finger must be ZONE_EDGE_PX past the line between two zones to be in the next one, so
// one resting on the line presses one button, not two in turn.
constexpr uint32_t SLIDE_STEP_MS = 48;
constexpr int ZONE_EDGE_PX = LCD_WIDTH / 34;
constexpr int SLIDE_BEGINS_PX = LCD_WIDTH / 20;  // a finger that has moved this far is no longer a still one
constexpr uint32_t SLIDE_OVER_MS = 400;          // and this long after it lifted, the zones it crossed have all been with the toy

struct Slide {
  int finger = -1;  // the zone the finger is in (0 A, 1 B, 2 C), -1 without one
  int shown = -1;   // the zone the toy sees
  uint32_t shownSince = 0;
  uint8_t queue[4] = {};  // the zones it has yet to see: at most 0.2 s of them, so a finger going to and fro fast does not run on afterwards
  int waiting = 0;

  void add(int zone) {
    const int last = waiting ? queue[waiting - 1] : shown;
    if (zone == last)
      return;
    const bool over = last >= 0 && abs(zone - last) == 2;  // from one side to the other: over the middle
    if (waiting + (over ? 2 : 1) > (int)sizeof queue)
      return;
    if (over)
      queue[waiting++] = 1;
    queue[waiting++] = (uint8_t)zone;
  }

  int step(bool down, int x, uint32_t now) {
    if (!down) {
      finger = -1;
    } else {
      int zone = x < LCD_WIDTH / 3 ? 0 : x < LCD_WIDTH * 2 / 3 ? 1 : 2;
      if (finger >= 0 && abs(zone - finger) == 1 && abs(x - LCD_WIDTH * max(zone, finger) / 3) < ZONE_EDGE_PX)
        zone = finger;
      if (zone != finger) {
        const bool touchBegins = finger < 0;
        finger = zone;
        if (touchBegins && !waiting) {  // a new touch acts at once
          shown = zone;
          shownSince = now;
        } else {
          add(zone);
        }
      }
    }
    if (waiting && now - shownSince >= SLIDE_STEP_MS) {
      shown = queue[0];
      shownSince = now;
      waiting--;
      memmove(queue, queue + 1, waiting);
    } else if (!waiting && finger < 0) {
      shown = -1;  // (Hold keeps the last one down a little longer)
    }
    return shown;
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
  const unsigned simulated = now < simulatedButtonsUntilMs ? simulatedButtons : 0, simulatedKeys = simulated >> INPUT_KEYS_SHIFT;
  keys.a |= (simulatedKeys & PIX_KEY_A) != 0;
  keys.b |= (simulatedKeys & PIX_KEY_B) != 0;
  keys.c |= (simulatedKeys & PIX_KEY_C) != 0;
  keyA = keys.a;
  keyB = keys.b;
  keyC = keys.c;

  static int x = 0, y = 0;  // kept: a held finger must not flicker between the chip's reports
  static uint32_t touchedAtMs = 0;
  static bool touchedOnce = false;
  // All three of the toy's buttons at once (it heals a sick Tamagotchi that way): the screen's zones take one finger each, and the chip
  // sees two fingers at most, so two fingers down in two different zones are A, B and C together. So are the board's three keys
  // held together.
  static uint32_t twoAtMs = 0;
  static bool twoOnce = false;
  int xs[2], ys[2];
  const bool touchReady = !touchOff && !(touchWoke && now - touchWokeMs < TOUCH_WAKE_MS);
  int fingers = touch && touchReady ? touchReadAll(xs, ys, 2) : 0;
  if (now < simulatedTouchUntilMs) {
    fingers = 1;
    xs[0] = simulatedX;
    ys[0] = simulatedY;
  }
  if (fingers > 0) {
    x = xs[0], y = ys[0];
    touchedAtMs = now;
    touchedOnce = true;
    if (fingers > 1 && inputZoneAt(xs[0]) != inputZoneAt(xs[1])) {
      twoAtMs = now;
      twoOnce = true;
    }
  }
  const bool touchedNow = touchedOnce && now - touchedAtMs < TOUCH_RELEASE_MS;
  const bool all = (keys.a && keys.b && keys.c) || (touchedNow && twoOnce && now - twoAtMs < TOUCH_RELEASE_MS && !screenMenuOpen());
  const int photo = photoNow;
  // The Replay mod's circle goes over all three zones: from the moment it looks like one, the toy sees no more of that finger.
  static bool circling = false;
  if (boardReplayRecording() && !screenMenuOpen()) {
    boardReplayFinger(fingers > 0, x, y, now);
    circling = touchedNow && (circling || boardReplayCurving());
  } else {
    boardReplayNoFinger();
    circling = false;
  }
  const bool touched = touchedNow && !circling;
  // What a touch is, settled where it begins and kept until the finger lifts: one of the colour dots (drawn while the toy's camera is
  // on), the "Photo" button, the toy's little camera, or the zones. Nothing at all where the dots were a moment ago: they go while the toy saves a
  // photo, and a second tap on one was C there, kept until the view came back, which it then left.
  static enum { ON_ZONES, ON_DOT, ON_BUTTON, ON_ICON, ON_NOTHING } touchOn = ON_ZONES;
  static bool touchWas = false;
  static uint32_t touchBeganMs = 0, iconShutterMs = 0;
  static bool iconShutter = false;
  static int zoneX = -1;  // in a camera view the finger stays in the zone it came down in: the middle one is the shutter there
  if (touched && !touchWas) {
    const bool menu = screenMenuOpen(), icon = photo == PIX_PHOTO_ICON;
    // The button is there in every scene, as the toy's own is (the owner, 31 December). The picture over the whole panel leaves no room for it, and
    // the owner can hide it: its place then works only where the toy may take a photo and shows no camera of its own, and never above the dots.
    const bool dots = screenColourDots() && !menu, shows = screenShutterShown() && !screenStretched();
    const bool button = shows || (!dots && (photo == PIX_PHOTO_KEYS || photo == PIX_PHOTO_UNKNOWN));
    const bool onButton = !menu && button && screenPhotoButtonAt(x, y);
    const bool dotsAway = !dots && !menu && (photo == PIX_PHOTO_VIEW || photo == PIX_PHOTO_BUSY);
    const int dot = (dots || dotsAway) && !onButton ? screenDotAt(x, y) : -1;
    touchOn = dot >= 0                                    ? (dots ? ON_DOT : ON_NOTHING)
              : onButton                                  ? ON_BUTTON
              : !menu && icon && screenCameraIconAt(x, y)    ? ON_ICON
                                                             : ON_ZONES;
    if (touchOn == ON_DOT)
      colourTap = dot;
    touchBeganMs = now;
    zoneX = shutterOnB(photo) ? x : -1;
    menuTapped |= menu;
    menuTapX = x;
    menuTapY = y;
  }
  if (touched && touchOn == ON_ICON && !screenCameraIconAt(x, y))
    touchOn = ON_ZONES;  // it was the beginning of a slide
  if (!touched && touchWas && touchOn == ON_ICON && now - touchBeganMs < ICON_TAP_MS) {
    iconShutter = true;
    iconShutterMs = now;
  }
  if (now - iconShutterMs >= INPUT_TAP_MS)
    iconShutter = false;
  static int beganX = 0;
  if (touched && !touchWas) {
    beganX = x;
    sliding = false;
  } else if (touched && abs(x - beganX) >= SLIDE_BEGINS_PX) {
    sliding = true;
  } else if (now - touchedAtMs > SLIDE_OVER_MS) {
    sliding = false;
  }
  touchWas = touched;
  // the zone the finger presses now: sliding to another one moves the press (with two fingers down there is no one zone)
  static Slide slide;
  const int shown = slide.step(touched && touchOn == ON_ZONES && !all, zoneX >= 0 ? zoneX : x, now);
  static const uint8_t ZONE_KEYS[3] = {PIX_KEY_A, PIX_KEY_B, PIX_KEY_C};
  const unsigned zone = shown < 0 ? 0u : ZONE_KEYS[shown];

  static Hold holds[4];  // A, B, C, shutter
  // A finger sliding from one zone into the next: the zone it left is up at once, not INPUT_TAP_MS later (the toy's slide across its
  // three pads, as in cooking, wants the first button up by the time the third goes down).
  static unsigned lastZone = 0;
  if (zone && lastZone && zone != lastZone)
    holds[lastZone == PIX_KEY_A ? 0 : lastZone == PIX_KEY_B ? 1 : 2].cut(now);
  lastZone = zone;
  // Whether a press of B is the toy's B or its shutter is settled when it goes down: taking the photo must not turn it into the other one.
  static bool bWas = false, bIsShutter = false;
  const bool b = keys.b || zone == PIX_KEY_B;
  if (b && !bWas)
    bIsShutter = shutterOnB(photo);
  bWas = b;
  const bool shutter = (b && bIsShutter && !all) || (touched && touchOn == ON_BUTTON) || iconShutter;
  // C while the toy takes no button (a camera view starts or saves): kept until it does, and pressed then until the view is left. The toy sees
  // nothing of it before that: it only takes a press that begins while it is looking.
  static bool cWas = false;
  static uint32_t notSavingMs = 0, notViewMs = 0;
  if (photo != PIX_PHOTO_BUSY)
    notSavingMs = now;
  if (photo != PIX_PHOTO_VIEW)
    notViewMs = now;
  const bool c = keys.c || zone == PIX_KEY_C, saving = photo == PIX_PHOTO_BUSY && now - notSavingMs < SAVING_MS;
  const uint32_t viewMs = now - notViewMs;  // how long the view has been there
  if (c && !cWas && (saving || (photo == PIX_PHOTO_VIEW && viewMs < KEPT_WAIT_MS)) && !screenMenuOpen())
    backKept = true;
  cWas = c;
  if (shutter || (!saving && photo != PIX_PHOTO_VIEW) || viewMs > KEPT_GIVE_UP_MS)
    backKept = false;
  const bool pressKept = backKept && viewMs % KEPT_TURN_MS >= KEPT_WAIT_MS;
  const bool down[4] = {keys.a || zone == PIX_KEY_A || all || (simulated & PIX_KEY_A), (b && !bIsShutter) || all || (simulated & PIX_KEY_B),
                        (c && !backKept) || all || pressKept || (simulated & PIX_KEY_C), shutter || (simulated & PIX_KEY_SHUTTER)};
  unsigned mask = 0, plain = 0;
  for (int i = 0; i < 4; i++) {
    if (holds[i].step(down[i], now))
      mask |= 1u << i;  // PIX_KEY_A, _B, _C, _SHUTTER in that order
    if (i < 3 && down[i] && !holds[i].ignore)
      plain |= 1u << i;
  }
  for (int i = 0; i < 3; i++)
    if (plain & ~downNow & (1u << i))
      presses[i] = presses[i] + 1;
  downNow = plain;
  if (mask != currentMask)
    Serial.printf("[input] toy sees %s%s%s%s\n", mask & PIX_KEY_A ? "A " : "", mask & PIX_KEY_B ? "B " : "",
                  mask & PIX_KEY_C ? "C " : "", mask & PIX_KEY_SHUTTER ? "shutter" : mask ? "" : "nothing");
  currentMask = mask;
  shakePoll();
  polls = polls + 1;
}
