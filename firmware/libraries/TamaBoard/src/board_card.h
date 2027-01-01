// The microSD card's start, for the Smart and the Pix app. (The Tamagotchi app has its own, with its check line: romcard.cpp.)
#pragma once

#include <Arduino.h>
#include <SPI.h>

// Starts the card and its files on `spi`, as SD. A card that does not start as the card library expects gets more tries, as in the
// Tamagotchi app since 12 December: the same again, the library's tolerant start, then slower. Until 31 December only that app had them, so
// a card could give its game list there and be "No microSD card" in the Smart and the Pix. How it started is kept for the next call.
// `again`: a card that worked before and stopped answering: one try, the way it started then.
// Never formats. False: `spi` is closed again.
bool boardCardStart(SPIClass &spi, bool again = false);
// After a start that failed: a card is in the slot all the same (it cannot be read).
bool boardCardAnswers();
