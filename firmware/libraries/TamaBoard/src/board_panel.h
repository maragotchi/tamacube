// The AMOLED panel as the apps start it: Arduino_CO5300, with two things of its own.
//
// After a software restart with the loading screen up (boardLoadingSurvivedRestart) its start leaves the panel alone: no reset, no init
// commands (it is still set up from before the restart), so the picture stays.
//
// It can take pixels in the order in which the panel itself refreshes: ownWindow(). The board hangs turned by a quarter, so one of the panel's
// own lines is a column of what we see, and its refresh runs from the left to the right (from the right to the left with the screen turned
// over). Whatever the library draws comes row by row, and the panel turns it by itself (bit 5 of its direction register). board_pace.h
// has what goes with it.
//
// Include only where the Arduino_GFX library is used. On the 1.54 the name stands for that board's LCD (board_lcd154.h).
#pragma once
#ifdef TAMA_BOARD_LCD154
#include "board_lcd154.h"
typedef Lcd154Panel BoardPanel;
#else
#include <Arduino_GFX_Library.h>
#include <driver/spi_master.h>

#include "TamaBoard.h"
#include "board_loading.h"
#include "board_pins.h"
#include "board_rest.h"

class BoardPanel : public Arduino_CO5300 {
 public:
  using Arduino_CO5300::Arduino_CO5300;

  // A window of `lines` of the panel's lines from `line` on, each from its dot `dot` on: the pixels that follow fill one line after the other.
  // With the screen the usual way up line = x and dot = y; turned over (linesFromRight) line = 479 - x and dot = y. All four even.
  void ownWindow(int dot, int line, int dots, int lines) {
    setDirection(OWN);
    _bus->beginWrite();
    _bus->writeC8D16D16(CO5300_W_CASET, dot, dot + dots - 1);
    _bus->writeC8D16D16(CO5300_W_PASET, line, line + lines - 1);
    _bus->writeCommand(CO5300_W_RAMWR);
    _bus->endWrite();
    _currentW = 0;  // the library's note of its last window holds no longer
  }
  bool linesFromRight() const {
    return over;
  }
  void writeAddrWindow(int16_t x, int16_t y, uint16_t w, uint16_t h) override {
    setDirection(TURNED);
    Arduino_CO5300::writeAddrWindow(x, y, w, h);
  }
  // Once at the start, and whenever the screen has been turned over (boardSaveRotation).
  void applyDirection() {
    over = boardRotationFlipped();
    direction = NONE;
  }

 protected:
  void tftInit() override {
    if (!boardPanelKeepPicture())
      Arduino_CO5300::tftInit();
  }

 private:
  enum Direction : uint8_t { NONE, TURNED, OWN };
  static constexpr uint8_t DOTS_BACKWARDS = 0x40;  // the one bit of boardMadctl() that stays in its own order: no rows for columns, its lines as it refreshes them
  Direction direction = NONE;
  bool over = false;

  void setDirection(Direction want) {
    if (want == direction)
      return;
    _bus->writeC8D8(CO5300_W_MADCTL, want == OWN ? boardMadctl() & DOTS_BACKWARDS : boardMadctl());
    direction = want;
    delay(18);  // the panel may take it only at its next refresh (its sister chip's data sheet says so)
  }
};

// Lines of the panel on their way to its memory, one after the other: begin(), then room() and send() as often as it takes, then end(). While one
// half of the band goes out the other is filled. Before each line the clock rests for a moment (board_rest.h); short ones, as a few rows of the frame
// are, go out together: at 168 dots nothing was lost.
class BoardLines {
 public:
  BoardLines(BoardPanel *panel, spi_device_handle_t device, uint16_t *band, size_t bandBytes) : panel(panel), device(device), band(band), half(bandBytes / 4 & ~(size_t)1) {}
  size_t pixels() const { return half; }  // that fit at once
  void begin(int dot, int line, int dots, int lines) {
    panel->ownWindow(dot, line, dots, lines);
    spi_device_acquire_bus(device, portMAX_DELAY);
    digitalWrite(LCD_CS, LOW);
    started = onItsWay = false;
    k = 0;
    this->dots = dots;
  }
  uint16_t *room() { return band + k * half; }
  void send(size_t count) {
    const uint16_t *from = room();
    k ^= 1;
    if (dots <= LONGEST_WITHOUT_REST || count % dots) {
      transfer(from, count, 0);
      return;
    }
    for (size_t lines = count / dots, n; lines; lines -= n, from += n * dots) {
      n = min(lines, (size_t)BOARD_REST_LINES);
      transfer(from, n * dots, n);
    }
  }
  void finish() {
    if (onItsWay) {
      boardRestWait(rest[turn]);
      spi_device_polling_end(device, portMAX_DELAY);
    }
    onItsWay = false;
  }
  void end() {
    finish();
    digitalWrite(LCD_CS, HIGH);
    spi_device_release_bus(device);
  }

 private:
  static constexpr int LONGEST_WITHOUT_REST = 168;  // dots of a line

  void transfer(const uint16_t *from, size_t count, int lines) {
    finish();
    turn ^= 1;
    spi_transaction_ext_t &t = sent[turn];
    t = {};
    t.base.flags = SPI_TRANS_MODE_QIO;
    if (!started) {
      t.base.cmd = 0x32;       // quad pixel write
      t.base.addr = 0x003c00;  // to the panel's memory
    } else {                   // the pixels go on where the last ones ended: no command, no address
      t.base.flags |= SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
    }
    t.base.tx_buffer = from;
    t.base.length = count * 16;
    rest[turn] = {from, dots, lines, !started, (uint8_t)turn, false};
    if (lines > 1)
      t.base.user = &rest[turn];
    spi_device_polling_start(device, &t.base, portMAX_DELAY);
    started = onItsWay = true;
  }

  BoardPanel *panel;
  spi_device_handle_t device;
  uint16_t *band;
  size_t half;
  spi_transaction_ext_t sent[2] = {};
  BoardRest rest[2] = {};
  bool started = false, onItsWay = false;
  int k = 0, dots = 0, turn = 0;
};
#endif
