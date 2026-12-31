// Shake the board hard for a screenshot, in the Smart's and the Pix's apps: what counts as a shake, and Settings > Shake screenshot and
// Shake calibration. The limits, the counting and the settings are the Tamagotchi app's (its shake.cpp, which keeps its own code), so the
// switch and the calibration made in one app hold in the others. The readings come from board_motion.h, one every BOARD_MOTION_EVERY_MS.
#pragma once
#include <stdint.h>

bool boardShakeEnabled();
void boardShakeSetEnabled(bool on);
// The next reading. True: that was a shake, take the picture now.
bool boardShakeSeen(const int16_t xyz[3], uint32_t ms);

// The calibration: shaken this many times, held still after each, and the limit is set from how hard. Fewer: the limit stays.
constexpr int BOARD_SHAKES = 3;
void boardShakeCalibrateBegin(uint32_t ms);
int boardShakeCalibrate(const int16_t xyz[3], uint32_t ms);  // the next reading: how many shakes have counted so far
