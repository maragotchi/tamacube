#include "shake.h"

#include <Arduino.h>
#include <board_frame.h>
#include <board_mods.h>
#include <board_motion.h>
#include <board_replay.h>
#include <board_shake.h>
#include <board_shot.h>
#include <board_touch.h>

#include "game.h"
#include "pixflash.h"
#include "screen.h"

// /pix_party.bin's are pix_party_0001.png and on: named after the game's file, as the Tamagotchi app's are
static void pictureName(char (&name)[24]) {
  strlcpy(name, game().romPath + 1, sizeof name);
  if (char *dot = strrchr(name, '.'))
    *dot = 0;
}

// The flash cache leaves 1.4 MB of the PSRAM for the menu, and the menu has this back when it opens.
void replayBegin() {
  static constexpr BoardReplayGame GAME = {
      .cells = 128 * 128,
      .most = 256 * 1024,
      .least = 96 * 1024,
      .leaveFree = 650 * 1024,
      .colour = nullptr,
      .look = nullptr,
      .flash = boardFlashStart,
      .open = [](File *file, char *path, size_t size) {
        char name[24];
        pictureName(name);
        return boardShotOpen(file, path, size, name, "gif", esp_timer_get_time() + 2000);
      },
  };
  boardReplayBegin(GAME);
}
bool replayWanted() {
  return boardModOn(MOD_REPLAY) && touchAvailable();
}

void screenshotNow() {
  char name[24];
  pictureName(name);
  if (boardShotTake(name, screenPicture()))
    boardFlashStart();
}

void shakePoll() {
  static uint32_t lastReadMs = 0;
  const uint32_t now = millis();
  if (screenMenuOpen() || now - lastReadMs < BOARD_MOTION_EVERY_MS)
    return;  // (the menu's shake calibration has the sensor for itself)
  lastReadMs = now;
  const bool on = boardShakeEnabled() && !screenToyOff();
  if (!on && !boardMotionOn())
    return;
  if (on != boardMotionOn()) {
    boardMotionSet(on);  // its first reading comes later
    return;
  }
  int16_t xyz[3];
  if (boardMotionRead(xyz) && boardShakeSeen(xyz, now))
    screenshotNow();
}

// The card is slow and the toy must not wait for it: a task of its own writes the picture a little at a time, on the other processor core.
static volatile bool writing = false;

static void writeShot(void *) {
  while (boardShotWaiting() || boardReplaySaving()) {
    pixFlashLock();
    boardShotStep();
    boardReplayWriteStep();
    pixFlashUnlock();
    vTaskDelay(pdMS_TO_TICKS(BOARD_SHOT_REST_MS));
  }
  writing = false;
  vTaskDelete(nullptr);
}

void screenshotPoll() {
  if ((!boardShotWaiting() && !boardReplaySaving()) || writing)
    return;
  writing = true;
  if (xTaskCreatePinnedToCore(writeShot, "shot", 6144, nullptr, 1, nullptr, 0) == pdPASS)
    return;
  writing = false;  // no memory for it: here, a little on every pass
  pixFlashLock();
  boardShotStep();
  boardReplayWriteStep();
  pixFlashUnlock();
}

void screenshotFinish() {
  while (boardShotWaiting() || boardReplaySaving()) {
    screenshotPoll();
    delay(BOARD_SHOT_REST_MS);
  }
  boardReplayStop();  // (before a restart its memory is wanted)
}
