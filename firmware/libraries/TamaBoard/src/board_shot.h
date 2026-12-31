// A screenshot of a game with a 128 x 128 picture (the Smart, the Pix): /screenshots/<game>_NNNN.png on the card, 384 x 384 as the panel shows
// it, numbered per game like the Tamagotchi app's (its shake.cpp takes its own). It is written a little at a time, so the game never waits
// long for the card.
#pragma once
#include <FS.h>
#include <stdint.h>

// Keeps a copy of the picture (RGB565) to be written. `game`: letters, digits, - and _, 23 at most. False: the one before is still being
// written, or there is no memory. From any task.
bool boardShotTake(const char *game, const uint16_t *picture);
bool boardShotWaiting();   // one is being written
// Writes for about 2 ms. For one task, with the card its own for that long; again after a rest of BOARD_SHOT_REST_MS while boardShotWaiting().
void boardShotStep();
constexpr uint32_t BOARD_SHOT_REST_MS = 8;

// The next free /screenshots/<game>_NNNN.<ending>, made and open for writing, for the Replay mod's GIFs too. By the task that writes the
// screenshots. 1: done, 0: not found by `until` (esp_timer_get_time()), ask again, -1: the card can't be written.
int boardShotOpen(File *file, char *path, size_t size, const char *game, const char *ending, int64_t until);
