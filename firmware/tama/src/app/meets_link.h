#pragma once

// Meets / On / Some toy-to-toy link (play date, gift, marry, travel) between two devices.
//
// The game has a whole IrDA stack of its own and only needs its infrared port's bytes carried to the other toy (src/meets/meets_core.h,
// "the infrared port"). Here they go over the same radio the other games' links use (link.h): on while the game has the port in use,
// which is from choosing a link in its menu to the end of it, and off again a few seconds later.

#include <stdint.h>

struct MeetsCore;

void meetsLinkAttach(MeetsCore *core);            // gives the core its infrared port; call once, before the core runs
void meetsLinkTick(MeetsCore *core, uint32_t ms);  // call from the loop that runs the core
void meetsLinkReport(MeetsCore *core);             // serial Q: how the link stands
void meetsLinkService(MeetsCore *core);          // the pipe and the radio looked after once more: after a tick, and while a picture goes out
