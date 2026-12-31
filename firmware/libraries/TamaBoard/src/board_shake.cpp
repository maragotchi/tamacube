#include "board_shake.h"

#include <Arduino.h>
#include <Preferences.h>
#include <math.h>

#include "board_motion.h"

constexpr const char *ENABLED_KEY = "shakeshot", *PEAK_KEY = "shakepeak";  // in the "tama" namespace every app shares; the limit in tenths of a g
constexpr float DEFAULT_PEAK_G = 2.5f, LOWEST_PEAK_G = 2.0f, HIGHEST_PEAK_G = 4.5f, CALM_MAX_G = 1.6f;
constexpr int PEAKS_NEEDED = 2;  // over the limit, back under the calm level, and over it again within the window
constexpr uint32_t WINDOW_MS = 1000, COOLDOWN_MS = 3000;

static int8_t enabled = -1;  // not read from the settings yet
static float peakG = DEFAULT_PEAK_G;

static void loadSettings() {
  if (enabled >= 0)
    return;
  Preferences nvs;
  nvs.begin("tama", true);
  enabled = nvs.getBool(ENABLED_KEY, true);
  const uint8_t kept = nvs.getUChar(PEAK_KEY, 0);
  nvs.end();
  if (kept >= LOWEST_PEAK_G * 10 && kept <= HIGHEST_PEAK_G * 10)
    peakG = kept / 10.0f;
}

bool boardShakeEnabled() {
  loadSettings();
  return enabled;
}

void boardShakeSetEnabled(bool on) {
  loadSettings();
  enabled = on;
  Preferences nvs;
  nvs.begin("tama", false);
  nvs.putBool(ENABLED_KEY, on);
  nvs.end();
}

static float strength(const int16_t xyz[3]) {  // all three axes together, in g: 1.0 lying still
  const float x = xyz[0], y = xyz[1], z = xyz[2];
  return sqrtf(x * x + y * y + z * z) / BOARD_MOTION_ONE_G;
}

bool boardShakeSeen(const int16_t xyz[3], uint32_t ms) {
  static uint32_t firstPeakMs = 0, quietUntilMs = 0;
  static int peaks = 0;
  static bool above = false;
  loadSettings();
  const float g = strength(xyz);
  if (peaks && ms - firstPeakMs > WINDOW_MS)
    peaks = 0;  // the shake stopped short
  if (above) {
    above = g >= min(CALM_MAX_G, peakG - 0.5f);
    return false;
  }
  if (g <= peakG)
    return false;
  above = true;
  if (!peaks++)
    firstPeakMs = ms;
  if (peaks < PEAKS_NEEDED)
    return false;
  peaks = 0;
  if (!enabled || (int32_t)(ms - quietUntilMs) < 0)
    return false;
  quietUntilMs = ms + COOLDOWN_MS;
  Serial.printf("[shake] shaken, %.1f g\n", g);
  return true;
}

// A shake counts once, at its strongest, when it is over: it went over CAL_FLOOR_G, then the board was held still for CAL_PAUSE_MS. The limit
// is a share of the middle one, so that a gentle hand reaches it and a hard one does not reach it by accident.
constexpr float CAL_FLOOR_G = 1.8f, CAL_SHARE = 0.7f;
#ifdef TAMA_BOARD_LCD154
constexpr float CAL_STILL_LOW_G = 0.6f, CAL_STILL_HIGH_G = 1.55f;  // wider: its sensor reads 1.15 g lying on a table (the Tamagotchi app's shake.cpp)
#else
constexpr float CAL_STILL_LOW_G = 0.7f, CAL_STILL_HIGH_G = 1.3f;
#endif
constexpr uint32_t CAL_PAUSE_MS = 350, CAL_SETTLE_MS = 100;  // (the first readings after the sensor comes on are not settled yet)
static_assert(BOARD_SHAKES == 3, "the middle one of three");
static float calTops[BOARD_SHAKES], calTop = 0;
static int calCount = 0;
static uint32_t calStartMs = 0, calStillMs = 0;

void boardShakeCalibrateBegin(uint32_t ms) {
  calCount = 0;
  calTop = 0;
  calStartMs = ms;
  calStillMs = 0;
}

int boardShakeCalibrate(const int16_t xyz[3], uint32_t ms) {
  if (calCount >= BOARD_SHAKES || ms - calStartMs < CAL_SETTLE_MS)
    return calCount;
  const float g = strength(xyz);
  if (g > CAL_FLOOR_G && g > calTop)
    calTop = g;
  if (g < CAL_STILL_LOW_G || g > CAL_STILL_HIGH_G) {
    calStillMs = 0;
    return calCount;
  }
  if (!calStillMs)
    calStillMs = ms;
  if (!calTop || ms - calStillMs < CAL_PAUSE_MS)
    return calCount;
  Serial.printf("[shake] calibration: shake %d of %d, %.1f g\n", calCount + 1, BOARD_SHAKES, calTop);
  calTops[calCount++] = calTop;
  calTop = 0;
  if (calCount == BOARD_SHAKES) {
    const float middle = max(min(calTops[0], calTops[1]), min(max(calTops[0], calTops[1]), calTops[2]));
    loadSettings();
    peakG = roundf(constrain(middle * CAL_SHARE, LOWEST_PEAK_G, HIGHEST_PEAK_G) * 10) / 10;
    Preferences nvs;
    nvs.begin("tama", false);
    nvs.putUChar(PEAK_KEY, (uint8_t)lroundf(peakG * 10));
    nvs.end();
    Serial.printf("[shake] calibrated: middle %.1f g, limit %.1f g\n", middle, peakG);
  }
  return calCount;
}
