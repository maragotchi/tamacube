// A rest before every line that goes to the 2.16's panel, made by the chip's own SPI unit.
//
// Sent straight on at 80 MHz the panel loses the first dots of a line here and there: dark specks where every line begins, which is along the top
// edge of a game's picture (it goes out by columns). With a moment's rest of the clock before each line they are gone (seen on the owner's
// board, 31 December). Made by the program, a transfer for each line, the rest costs 14 us: more than the refresh leaves (board_pace.h). So the lines
// are a chain: before each one the unit reads its own settings from memory, waits as long as it is told to, and goes on without the program.
//
// The app's SPI device for the pixels must have boardRestBefore as its `pre_cb`; without it everything goes out as before, with no rests.
#pragma once
#include <driver/spi_master.h>

constexpr int BOARD_REST_LINES = 16;          // of a chain, at most
extern uint32_t boardRestClocks;              // 80 to the microsecond

struct BoardRest {  // what goes into the transfer's `user`, for boardRestBefore
  const uint16_t *from;
  int dots, lines;
  bool first;       // the picture's first line is in it: only that one has the command and the address before it
  uint8_t which;    // of the two chains: one is being made while the other goes out
  volatile bool on; // the callback was there and has made the chain
};
void boardRestBefore(spi_transaction_t *t);  // the device's pre_cb
void boardRestWait(BoardRest &rest);         // until the last line is out; then the driver may look for the end of its transfer
