#pragma once

// The toy-to-toy link of the Connection v3, the Uratama, the Tama-Go and the Friends (GAME, PRESENT, VISIT, marriage, BFF BUMP, VISIT BUMP)
// between two devices, over the radio the other games' links use (link.h).
//
// The radio goes on when the game first listens for another toy (its STAND BY or CONNECT screen) and off 20 s after it last did. On the v3, the
// Uratama and the Tama-Go one toy waits on STAND BY and the other presses B once more, as on the real toys. Each of the four has a family of its
// own, so a v3 pairs with a v3 only.

#include <stdint.h>

#include "../tamago/tamago_core.h"
#include "../tamago/toylink.h"

ConIr *toyLinkAttach(uint8_t family);  // once, before the game runs; the infrared port to give the v3's or the Uratama's core
bool toyLinkUp();                      // the radio is on for this link
void toyLinkStop();                    // radio off now (the web page's own link takes over, the toy's test mode)

// The v3 and the Uratama. `now`: the toy's time in its 4 MHz clock.
bool toyLinkIrHold(uint64_t now);  // the toy is to stand still: the other toy's answer is on its way (con_ir.h conir_hold)
void toyLinkIrTick(uint64_t now);  // after each run of the toy: at least once a pass, every 8 ms of its time while the radio is on

void toyLinkPacketTick(TamaGo *core);  // the Tama-Go and the Friends, once a pass

void toyLinkReport();  // serial Q
