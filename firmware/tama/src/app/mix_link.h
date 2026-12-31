#pragma once

// The m!x's toy-to-toy link (play, fortune, item exchange, propose) between two devices, and with a Meets / On through that game's
// "TAMA m!x" entry.
//
// The m!x carries the same IrDA stack as the Meets / On and only needs its infrared port's bytes taken to the other toy
// (core/inc/l27.h). They go over the radio the other games' links use (link.h), in the Meets / On link's records and under its
// family (meets_link.h, meets/meets_irpipe.h), so a device running an m!x and one running a Meets / On find each other.
// The radio is on while the game has the port in use, from choosing a link in its menu to the end of it, and off a few seconds later.

#include <stdint.h>

void mixLinkAttach();           // gives the core's port its other end; call once, before the game runs
void mixLinkTick(uint32_t ms);  // once a pass of the loop that runs the game
void mixLinkAfterTick();        // after every tick of the game: the bytes are looked after about once a millisecond of game time
void mixLinkWhileWaiting();     // while the loop waits for the picture to go out and the game has nothing to run
bool mixLinkHasRadio();         // the radio is up for an m!x's link
void mixLinkReport();           // serial Q: how the link stands (prints nothing for other games)
