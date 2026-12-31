// boardPictureColumns (board_picture.h) for the 1.54's LCD: the same picture in the 480 x 480 the apps draw for, halved: 192 x 192 of the LCD's
// pixels, or all 240 x 240 stretched. It goes out row by row, in the order in which this LCD refreshes, what lies over it (the battery icon, the
// Pix's colour dots) with it. Until 30 December the columns under those went out by themselves, from the left to the right: with the dots that
// was most of the picture, and 55 ms of a line going across. Only through board_picture.h.
#pragma once
#include <type_traits>

template <int SIDE, class Over, class Rest, class Colour>
int boardPictureColumns(BoardPanel *panel, spi_device_handle_t, uint16_t *band, size_t bandBytes, BoardPictureView picture, uint32_t bands, bool stretched, Over over,
                        Rest rest, Colour, int overEnd = LCD_HEIGHT) {
  static_assert(std::is_same_v<Colour, std::remove_cv_t<decltype(boardHighFirst)>>, "the picture's own colours: nothing else is made here");
  constexpr int BANDS = BOARD_PICTURE_BANDS, SCALE = BOARD_FRAME_PICTURE / SIDE;
  const int edge = stretched ? 0 : BOARD_FRAME_W, dots = stretched ? LCD_WIDTH : BOARD_FRAME_PICTURE, wide = dots / BANDS;
  // the picture's row or column that each of the panel's shows
  const uint8_t *const table = stretched ? BoardStretch<SIDE>::ROW : BoardTimes<SCALE>::ROW;
  const int dotsOf = stretched ? sizeof BoardStretch<SIDE>::ROW : sizeof BoardTimes<SCALE>::ROW, pixelsOf = table[dotsOf - 1] + 1;
  uint16_t at[LCD_WIDTH];
  for (int i = 0; i < dots; i++)
    at[i] = (uint16_t)(i / dotsOf * pixelsOf + table[i % dotsOf]);
  const auto pixel = [=](int column, int row) { return picture.pixels[column * picture.across + row * picture.down]; };

  uint16_t *const two = band;  // two of the panel's columns, for `over`, which works on whole ones; the pixels for the LCD come after them
  uint16_t *const made = band + 2 * LCD_HEIGHT;
  const int room = (int)(bandBytes / 2) - 2 * LCD_HEIGHT;
  const auto pushRows = [&](int from, int to) {  // columns [from, to) of the LCD, from the picture's edge
    const int n = to - from, most = max(1, room / n);
    for (int y = 0; y < dots / 2; y += most) {
      const int rows = min(most, dots / 2 - y);
      uint16_t *out = made;
      for (int r = y; r < y + rows; r++) {
        const uint16_t *const a = picture.pixels + at[2 * r] * picture.down, *const b = picture.pixels + at[2 * r + 1] * picture.down;
        for (int x = from; x < to; x++) {
          const int c0 = at[2 * x] * picture.across, c1 = at[2 * x + 1] * picture.across;
          *out++ = c0 == c1 && a == b ? a[c0] : boardAverage(a[c0], a[c1], b[c0], b[c1]);
        }
      }
      for (int x = from; x < to && edge + 2 * y < overEnd; x++) {
        for (int k = 0; k < 2; k++) {
          for (int i = 2 * y; i < 2 * (y + rows); i++)
            two[k * dots + i] = (uint16_t)boardHighFirst(pixel(at[2 * x + k], at[i]));
        }
        const bool first = over(two, edge + 2 * x, edge), second = over(two + dots, edge + 2 * x + 1, edge);
        if (!first && !second)
          continue;
        uint16_t *o = made + (x - from);
        for (int i = 2 * y; i < 2 * (y + rows); i += 2, o += n)
          *o = boardAverage(boardLowFirst(two[i]), boardLowFirst(two[i + 1]), boardLowFirst(two[dots + i]), boardLowFirst(two[dots + i + 1]));
      }
      panel->pushPixels(edge / 2 + from, edge / 2 + y, n, rows, made);
    }
  };

  rest();  // the keys and the touch screen: not between two pieces
  for (int i = 0, to; i < BANDS; i = to) {
    for (to = i; to < BANDS && (bands >> to & 1); to++)
      ;
    if (to == i) {
      to++;
      continue;
    }
    pushRows(i * wide / 2, (to * wide + 1) / 2);  // stretched, a band is 7.5 of the LCD's columns: whole ones
  }
  return 0;  // (this LCD is not written at its refresh's pace)
}
