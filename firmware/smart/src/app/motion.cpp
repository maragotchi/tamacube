#include "motion.h"

#include <Arduino.h>
#include <board_frame.h>
#include <board_motion.h>
#include <board_mods.h>
#include <board_replay.h>
#include <board_shake.h>
#include <board_shot.h>
#include <board_touch.h>
#include <math.h>

#include "../core/smart_if.h"
#include "romcache.h"
#include "screen.h"

constexpr int STEPS_LOW = 0x4a0;  // the game's steps of the day, 32 bits
constexpr uint32_t AFTER_GAME_MS = 4000;  // a shaking game is over and the hand still shakes

static volatile bool wantAsleep = false;  // set by the game's task, done by the one that polls: the bus belongs to that one
static int16_t latest[3];
static uint32_t lastReadMs = 0, readings = 0, missed = 0;
static volatile uint32_t simulatedFromMs = 0, simulatedMs = 0;
static volatile int simulatedHz = 0, simulatedPeak = 0;

void motionSetAsleep(bool now) {
  wantAsleep = now;
}

void motionScreenshot() {
  if (!screenMenuOpen() && romCacheOnCard() && boardShotTake("smart", screenPicture()))
    boardFlashStart();
}

// The page cache leaves 1.2 MB of the PSRAM for the menu, and the menu has this back when it opens.
void replayBegin() {
  static constexpr BoardReplayGame GAME = {
      .cells = 128 * 128,
      .most = 256 * 1024,
      .least = 96 * 1024,
      .leaveFree = 650 * 1024,
      .colour = nullptr,
      .look = nullptr,
      .flash = boardFlashStart,
      .open = [](File *file, char *path, size_t size) { return romCacheOnCard() ? boardShotOpen(file, path, size, "smart", "gif", esp_timer_get_time() + 2000) : -1; },
  };
  boardReplayBegin(GAME);
}
bool replayWanted() {
  return boardModOn(MOD_REPLAY) && touchAvailable();
}

// Shaken hard: a screenshot, as in the Tamagotchi app; the save task writes it (smart.ino). Not in the games that are played by shaking,
// nor right after one.
static void screenshotWhenShaken(uint32_t now) {
  static uint32_t gameMs = 0;
  if (sm_motion_game())
    gameMs = now;
  if (!screenMenuOpen() && now - gameMs >= AFTER_GAME_MS && boardShakeSeen(latest, now))
    motionScreenshot();
}

void motionPoll() {
  const uint32_t now = millis();
  if (now - lastReadMs < BOARD_MOTION_EVERY_MS)
    return;
  lastReadMs = now;
  const uint32_t shaken = now - simulatedFromMs;
  if (shaken < simulatedMs) {  // testing: a wave on one axis, half of it on the next, and the pull of the earth on the third
    const float w = sinf(2 * PI * simulatedHz * shaken / 1000.0f) * simulatedPeak;
    latest[0] = (int16_t)w;
    latest[1] = (int16_t)(w / 2);
    latest[2] = BOARD_MOTION_ONE_G;
  } else {
    const bool on = !wantAsleep;
    if (!boardMotionFound() || (!on && !boardMotionOn())) {
      sm_motion_stop();
      return;
    }
    if (on != boardMotionOn()) {
      boardMotionSet(on);  // its first reading comes later
      return;
    }
    if (!boardMotionRead(latest)) {
      missed++;
      return;
    }
    readings++;
  }
  sm_motion(latest[0], latest[1], latest[2]);
  screenshotWhenShaken(now);
}

void motionSimulate(int hz, int tenthsOfG, unsigned ms) {
  simulatedHz = hz;
  simulatedPeak = min(tenthsOfG, 79) * BOARD_MOTION_ONE_G / 10;
  simulatedFromMs = millis();
  simulatedMs = ms;
}

void motionPrint() {
  constexpr int G = BOARD_MOTION_ONE_G;
  Serial.printf("[motion] sensor %s, x %d y %d z %d mg, %u readings, %u missed; steps today %u\n",
                !boardMotionFound() ? "missing" : boardMotionOn() ? "on" : "off", latest[0] * 1000 / G, latest[1] * 1000 / G, latest[2] * 1000 / G,
                (unsigned)readings, (unsigned)missed, (unsigned)sm_peek(STEPS_LOW) | (unsigned)sm_peek(STEPS_LOW + 1) << 16);
}
