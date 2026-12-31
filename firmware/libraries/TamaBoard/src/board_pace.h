// Pictures without a seam: they go to the AMOLED in the order in which the panel itself refreshes, and as fast as its refresh goes.
//
// The CO5300 shows what is in its memory line by line, 59.6 times a second, all by itself. One of its lines is a column of what we see
// (board_panel.h). The apps used to send their pictures row by row: while the rows went down, the refresh went across, and where the two
// met the old picture and the new one were seen side by side, along a slanted line, at every change ("draws across the screen", the
// owner, 28 December). Now the columns go out one after the other, in the refresh's own direction and at its pace. So the two never meet:
// wherever the refresh is when a picture sets out, the writing stays as far behind it, or ahead of it, all the way across, and every
// refresh shows one whole picture, the old one or the new one. A seam is left only when both set out within the same few lines, or when a
// column goes out late: each millisecond is a seam in 6 of 100 pictures. So the task goes before the app's other ones while it sends, and
// they have the time between two pieces.
//
// Setting out right behind the refresh would leave none, but nothing on this board tells where the refresh is: the panel's signal for it
// (TE) ends on none of the ESP32's pins, and the panel answers no question (its command 45h and others, asked on all four data wires).
// Its speed was measured: under a black picture the refresh shows in the supply voltage (28 December, the board of the owner).
//
// For the 2.16 board.
#pragma once
#include <Arduino.h>
#include <esp_timer.h>

void boardSleepUntil(int64_t when);  // esp_timer_get_time()'s; to a few microseconds, and other tasks have the core meanwhile
int boardGoFirst();                  // this task before all others of an app, for something short; what it returns is for ...
void boardGoFirstEnd(int before);

class BoardPace {
 public:
  static constexpr int LINES = 496;  // of a refresh: 480 on the panel, 16 before and after them
  static constexpr float LINE_US = 1e6f / 59.6f / LINES;
  static constexpr int PIECE_LINES = 8;  // that may go out at once: they are written faster than the refresh comes by

  ~BoardPace() {
    if (start)
      boardGoFirstEnd(before);
  }
  // The line that sets out now. Every other line's turn is when the refresh would come to it, had it been at this one.
  void begin(int line) {
    before = boardGoFirst();
    first = line;
    start = esp_timer_get_time();
  }
  // Waits for a line's turn. `rest()` is what else wants looking at (the keys and the touch screen, 1.5 ms at most): only with time to
  // spare. Returns by how many microseconds the turn has been missed.
  template <class Rest>
  int wait(int line, Rest rest) const {
    const int64_t turn = start + (int64_t)((line - first) * LINE_US);
    while (turn - esp_timer_get_time() > 3000) {
      vTaskDelay(1);
      rest();
    }
    boardSleepUntil(turn);
    return (int)(esp_timer_get_time() - turn);
  }

 private:
  int first = 0, before = 0;
  int64_t start = 0;
};
