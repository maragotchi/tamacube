// Pacing: the emulated chip's clock is held to real time. After a hold-up (pages read from the card for a new screen) the game runs as
// fast as it can until it has caught up, within a fraction of a second; the sound plays from its buffer meanwhile. A longer hold-up is
// let go: the game then simply goes on from there. (It used to be slowed down by a factor that took seconds to climb back to 1.0 after
// every busy moment, which was most of what felt like lag.)
#pragma once
#include <Arduino.h>

// Runs the emulation up to "now" in a bounded slice, or rests when it is ahead. While the menu has the panel it only waits.
void pacerStep(bool menuOpen);

float pacerSpeed();  // the game's time against real time over the last half second: 1.0 is the toy's speed
uint32_t pacerFurthestBehindMs();  // the longest hold-up since the last call

// The app has just woken with the game: what the game is behind by now is let go, not caught up. (A care call out of sleep starts as the
// game wakes, a quarter of a second behind; caught up at full speed, its sound came faster than it can be played and was hurried.)
void pacerLetGo();
