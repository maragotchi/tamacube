#pragma once

// The 4U's and 4U+'s toy-to-toy link (GREETING, PLAY, EXCHANGE, PHOTO, PROPOSE) between two devices.
//
// The games talk through their NFC chip. The chip model (core/pn512.c) hands the frames one toy sends another to this file, which
// takes them to the other device over the radio the other games' links use (link.h), under a family of its own.
// The radio is on for 40 s from when the game's connection menu was last open, while the game calls another toy, and for three minutes
// after another toy was heard (core/fourulink.h): the player who is called opens the connection menu on their device and presses
// nothing more, the other picks the entry.

#include <stdint.h>

void fouruLinkAttach();           // gives the chip model its radio; call once, before the game runs
void fouruLinkTick(uint32_t ms);  // once a pass of the loop that runs the game
void fouruLinkAfterTick();        // after every tick of the game: during a transfer the radio is looked after about once a millisecond of game time
void fouruLinkWhileWaiting();     // while the loop waits for the picture to go out and the game has nothing to run
bool fouruLinkHasRadio();         // the radio is up for a 4U's link
void fouruLinkReport();           // serial Q: how the link stands (prints nothing for other games)
