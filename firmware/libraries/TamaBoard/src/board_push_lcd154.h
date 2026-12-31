// board_push.h for the 1.54's LCD: the same calls, in the 480 x 480 the apps draw for. Each of the LCD's pixels is the average of a block of
// 2 x 2 of them, as Lcd154Panel makes it for everything else. Only through board_push.h.
#pragma once

// The average of four RGB565 pixels.
static inline __attribute__((always_inline)) uint16_t boardAverage(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  constexpr uint32_t APART = 0x07E0F81F;  // green in the upper half: room for each colour to add up
  const uint32_t sum = ((a | a << 16) & APART) + ((b | b << 16) & APART) + ((c | c << 16) & APART) + ((d | d << 16) & APART);
  const uint32_t mean = sum >> 2 & APART;
  return (uint16_t)(mean | mean >> 16);
}
static inline uint16_t boardLowFirst(uint16_t c) {
  return (uint16_t)(c << 8 | c >> 8);
}

// `fill(out, row, rows)` writes `rows` whole rows of the rectangle, high byte first (board_push.h). The pixels are halved where they are.
template <class Fill>
void boardPush(BoardPanel *panel, spi_device_handle_t, uint16_t *band, size_t bandBytes, int x0, int y0, int w, int h, Fill fill, int step = 1) {
  if (w <= 0 || h <= 0)
    return;
  const int unit = step % 2 ? 2 * step : step, most = max(1, (int)(bandBytes / 2 / w) / unit) * unit;
  for (int y = 0; y < h; y += most) {
    const int rows = min(most, h - y);
    fill(band, y, rows);
    uint16_t *out = band;
    for (int r = 0; r < rows; r += 2) {
      const uint16_t *a = band + (size_t)r * w, *b = a + w;
      for (int x = 0; x < w; x += 2)
        *out++ = boardAverage(boardLowFirst(a[x]), boardLowFirst(a[x + 1]), boardLowFirst(b[x]), boardLowFirst(b[x + 1]));
    }
    panel->pushPixels(x0 / 2, (y0 + y) / 2, w / 2, rows / 2, band);
  }
}

// A rectangle of a canvas: `pixels` is its first one, `stride` pixels lie between a row and the next.
inline void boardPushCanvas(BoardPanel *panel, spi_device_handle_t, uint16_t *band, size_t bandBytes, const uint16_t *pixels, int stride, int x0, int y0, int w,
                            int h, bool = false) {
  if (w <= 0 || h <= 0)
    return;
  const int most = max(1, (int)(bandBytes / 2 / (w / 2)));  // the LCD's rows
  for (int y = 0; y < h / 2; y += most) {
    const int rows = min(most, h / 2 - y);
    uint16_t *out = band;
    for (int r = 0; r < rows; r++) {
      const uint16_t *a = pixels + (size_t)(y + r) * 2 * stride, *b = a + stride;
      for (int x = 0; x < w; x += 2)
        *out++ = boardAverage(a[x], a[x + 1], b[x], b[x + 1]);
    }
    panel->pushPixels(x0 / 2, y0 / 2 + y, w / 2, rows, band);
  }
}
