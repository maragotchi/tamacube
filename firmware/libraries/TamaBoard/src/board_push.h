// A rectangle to the AMOLED as fast as its bus goes: 384 x 384 pixels in about 8 ms, a menu's row in one. The panel library's own
// writePixels() cuts a picture into pieces of 1024 pixels and swaps every pixel's bytes by hand before it sends each: 41 ms for the
// same (the menus of the Smart and the Pix took 56 ms to move the selection by a row, 24 December 2026).
//
// The rectangle goes out as one long write: the panel's window is set once, then the pieces follow each other with the chip select held.
// While one half of the band is on its way the other is filled, so the bus hardly ever waits.
//
// An app whose `gfx` is a BoardPanel gets the ways below that send in the direction of the panel's own refresh (board_pace.h) instead.
//
// On the 1.54 the same calls halve what they are given and send it to that board's LCD (board_push_lcd154.h).
//
// For the 2.16 board's CO5300 on the QSPI bus of the Arduino_GFX library, through the app's own device on that bus (screenBegin in the
// Smart's and the Pix's screen.cpp). x, y, w and h must be even (the panel writes 2 x 2 pixels). Only for the task that has the panel.
#pragma once
#include <Arduino.h>
#include <driver/spi_master.h>

#include "board_pace.h"
#include "board_panel.h"
#include "board_pins.h"

// RGB565 as the panel wants it, the high byte first: two pixels at a time. `n` even, both on a 4-byte boundary.
// The asm line does nothing but hide from the compiler what the next one works out: when it builds for size (-Os, all of this firmware) it
// calls a library function for every byte swap it recognises, 41 cycles for two pixels instead of 10 (24 December 2026; the display
// library's writePixels() is slow for the same reason).
inline void boardSwapPixels(uint16_t *out, const uint16_t *in, int n) {
  uint32_t *o = (uint32_t *)out;
  const uint32_t *i = (const uint32_t *)in, *const end = i + n / 2;
  while (i < end) {
    const uint32_t v = *i++;
    uint32_t low = v & 0x00FF00FF;
    asm("" : "+r"(low));
    *o++ = low << 8 | (v >> 8 & 0x00FF00FF);
  }
}

#ifdef TAMA_BOARD_LCD154
#include "board_push_lcd154.h"
#else
// `fill(out, row, rows)` writes `rows` whole rows of the rectangle, from its row `row` on, high byte first (boardSwapPixels). It is
// called for `step` rows at a time, or a multiple of them (a picture drawn three times its size: 3).
template <class Gfx, class Fill>
void boardPush(Gfx *gfx, spi_device_handle_t device, uint16_t *band, size_t bandBytes, int x0, int y0, int w, int h, Fill fill, int step = 1) {
  if (w <= 0 || h <= 0)
    return;
  const size_t half = bandBytes / 2 & ~(size_t)3;
  const int most = max(1, (int)(half / ((size_t)w * 2) / step)) * step;
  gfx->startWrite();
  gfx->writeAddrWindow(x0, y0, w, h);
  gfx->endWrite();
  spi_device_acquire_bus(device, portMAX_DELAY);
  digitalWrite(LCD_CS, LOW);
  spi_transaction_ext_t sent[2] = {};
  bool onItsWay = false;
  for (int y = 0, k = 0; y < h; y += most, k ^= 1) {
    const int rows = min(most, h - y);
    uint16_t *out = band + k * (half / 2);
    fill(out, y, rows);
    if (onItsWay)
      spi_device_polling_end(device, portMAX_DELAY);
    spi_transaction_ext_t &t = sent[k];
    t = {};
    t.base.flags = SPI_TRANS_MODE_QIO;
    if (!y) {
      t.base.cmd = 0x32;       // quad pixel write
      t.base.addr = 0x003c00;  // to the panel's RAM (its command 0x2c)
    } else {                   // the pixels go on where the last piece ended: no command, no address
      t.base.flags |= SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
    }
    t.base.tx_buffer = out;
    t.base.length = (size_t)rows * w * 16;
    spi_device_polling_start(device, &t.base, portMAX_DELAY);
    onItsWay = true;
  }
  spi_device_polling_end(device, portMAX_DELAY);
  digitalWrite(LCD_CS, HIGH);
  spi_device_release_bus(device);
}

// A rectangle of a canvas: `pixels` is its first one, `stride` pixels lie between a row and the next.
template <class Gfx>
void boardPushCanvas(Gfx *gfx, spi_device_handle_t device, uint16_t *band, size_t bandBytes, const uint16_t *pixels, int stride, int x0, int y0,
                     int w, int h) {
  boardPush(gfx, device, band, bandBytes, x0, y0, w, h, [=](uint16_t *out, int row, int rows) {
    for (int r = 0; r < rows; r++)
      boardSwapPixels(out + (size_t)r * w, pixels + (size_t)(row + r) * stride, w);
  });
}

// ---- in the direction of the panel's refresh ----------------------------------------------------------------------------------------------
// The same as boardPush: `fill` writes rows, a few at a time, and they are turned here. Each few rows cross the whole width, so this is for what
// seldom changes: the frame round a game, a black panel.
template <class Fill>
void boardPush(BoardPanel *panel, spi_device_handle_t device, uint16_t *band, size_t bandBytes, int x0, int y0, int w, int h, Fill fill, int step = 1) {
  if (w <= 0 || h <= 0)
    return;
  BoardLines out(panel, device, band, bandBytes);
  const int unit = step % 2 ? 2 * step : step, most = max(1, (int)(out.pixels() / w) / unit) * unit;
  const bool fromRight = panel->linesFromRight();
  uint16_t *const made = band + out.pixels();  // the band's second half
  for (int y = 0; y < h; y += most) {
    const int rows = min(most, h - y);
    fill(made, y, rows);
    out.begin(y0 + y, fromRight ? LCD_WIDTH - x0 - w : x0, rows, w);
    uint16_t *o = out.room();
    const uint16_t *from = fromRight ? made + w - 1 : made;
    for (int i = 0; i < w; i++, from += fromRight ? -1 : 1) {
      for (int r = 0; r < rows; r++)
        *o++ = from[r * w];
    }
    out.send((size_t)w * rows);
    out.end();
  }
}

// A rectangle of a canvas, column by column: at the refresh's pace, or `atOnce`, with a seam for one refresh (a panel that is dark, or a picture that
// cannot wait 16 ms).
inline void boardPushCanvas(BoardPanel *panel, spi_device_handle_t device, uint16_t *band, size_t bandBytes, const uint16_t *pixels, int stride, int x0, int y0, int w,
                            int h, bool atOnce = false) {
  if (w <= 0 || h <= 0)
    return;
  BoardLines out(panel, device, band, bandBytes);
  BoardPace pace;
  const bool fromRight = panel->linesFromRight();
  const int first = fromRight ? LCD_WIDTH - x0 - w : x0, piece = constrain((int)(out.pixels() / h), 1, atOnce ? w : BoardPace::PIECE_LINES);
  out.begin(y0, first, h, w);
  for (int done = 0; done < w; done += piece) {
    const int n = min(piece, w - done);
    uint16_t *const o = out.room();
    // row by row: the canvas lies in the slow memory, and this way a line of its cache is read once
    const uint16_t *row = pixels + (fromRight ? w - 1 - done : done);
    for (int r = 0; r < h; r++, row += stride) {
      const uint16_t *in = row;
      uint16_t *to = o + r;
      for (int i = 0; i < n; i++, to += h, in += fromRight ? -1 : 1) {
        const uint32_t c = *in;
        *to = (uint16_t)(c << 8 | c >> 8);
      }
    }
    if (!done)
      pace.begin(first);
    else if (!atOnce)
      pace.wait(first + done, [] {});
    out.send((size_t)n * h);
  }
  out.end();
}
#endif
