// The volume: ten steps of 10 percent and Off (the owner, 31 December: "a setting that goes up/down by increments of ten percent"), one choice
// for every app. Until then each app had Off, Low, Medium and High, 10 dB apart: 0, 20, 60 and 100 percent are those, to the last bit.
#pragma once
#include <Arduino.h>
#include <Preferences.h>

constexpr int VOLUME_STEPS = 10;  // 100 percent
constexpr const char *VOLUME_KEY = "vol10";

// What was chosen, 0 to VOLUME_STEPS; where nothing was yet, what the app's own setting of before says (`before`: its NVS key).
inline int boardVolumeRead(Preferences &prefs, const char *before) {
  const uint8_t steps = prefs.getUChar(VOLUME_KEY, 255);
  if (steps <= VOLUME_STEPS)
    return steps;
  static const uint8_t WAS[4] = {0, 2, 6, 10};
  const uint8_t was = prefs.getUChar(before, 2);
  return WAS[was < 4 ? was : 2];
}
inline void boardVolumeWrite(Preferences &prefs, int steps) {
  prefs.putUChar(VOLUME_KEY, (uint8_t)steps);
}
// The sound chip's volume (es8311.h: 0 to 100, about 1.3 dB each) with `loudest` at 100 percent. Off is the samples', not the chip's.
constexpr int boardVolumeCodec(int steps, int loudest) {
  return loudest - 2 * (VOLUME_STEPS - (steps < 1 ? 1 : steps));
}
inline void boardVolumeText(int steps, char *out, size_t size) {
  if (steps)
    snprintf(out, size, "%d%%", steps * 100 / VOLUME_STEPS);
  else
    strlcpy(out, "Off", size);
}
