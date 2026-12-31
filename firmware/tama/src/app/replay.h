// The Replay mod in this app: which game is recorded and how it looks, and the touch chip, which sleeps in most of them. What it does and how is
// in TamaBoard's board_replay.h; the pictures come from display.cpp.
#pragma once
#include <stdint.h>

bool replayAvailable();          // this board has a touch screen
void replayStep(uint32_t ms);    // from the games' loops, once a pass, with no picture on its way: the finger, the memory, the card
