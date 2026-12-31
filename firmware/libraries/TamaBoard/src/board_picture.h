// A game's 128 x 128 picture on the 2.16's panel, in the Smart's and the Pix's apps: three times its size in the middle, with the frame of
// board_frame.h round it, or over the whole panel (Settings > Stretch to fit: 3.75 times its size, four of its pixels take 15 of the
// panel's). It goes out in bands of four of its rows, so that only what changed has to be sent.
#pragma once
#include <Arduino.h>
#include <esp_heap_caps.h>

#include <utility>

#include "board_frame.h"
#include "board_push.h"

constexpr int BOARD_PICTURE_SIDE = 128, BOARD_PICTURE_SCALE = 3, BOARD_PICTURE_BAND_ROWS = 4;
constexpr int BOARD_PICTURE_BANDS = BOARD_PICTURE_SIDE / BOARD_PICTURE_BAND_ROWS;
constexpr size_t BOARD_PICTURE_BAND_BYTES = (size_t)BOARD_FRAME_PICTURE * BOARD_PICTURE_BAND_ROWS * BOARD_PICTURE_SCALE * 2;  // a band as the panel gets it
static_assert(BOARD_PICTURE_SIDE * BOARD_PICTURE_SCALE == BOARD_FRAME_PICTURE, "the frame is what the picture leaves");

// The panel's row where a band starts. Stretched, every other band would start on an odd row, where the panel starts nothing: so they take 16
// and 14 rows in turn.
constexpr int BOARD_STRETCH_ROWS = 30;  // the panel's, for two bands
constexpr int boardPictureBandTop(int band, bool stretched) {
  return stretched ? band * BOARD_STRETCH_ROWS / 2 + (band & 1) : BOARD_FRAME_W + band * BOARD_PICTURE_BAND_ROWS * BOARD_PICTURE_SCALE;
}

// RGB565 as the panel wants it, the high byte first. The asm line does nothing: without it the compiler sees a whole word turned round in two of
// these next to each other and calls a slow function for it (as in board_push.h).
constexpr auto boardHighFirst = [](uint16_t c) __attribute__((always_inline)) -> uint32_t {
  uint32_t v = (uint16_t)(c << 8 | c >> 8);
  asm("" : "+r"(v));
  return v;
};

// Bands [from, to), through the app's own way to the panel: push(x0, y0, w, h, fill, step), as board_push.h has them. `over(row, x0, y, w)` may
// lay something over `w` pixels of the panel's row y from column x0 on, the high byte first; it says whether it did.
template <class Push, class Over>
void boardPictureSend(Push push, const uint16_t *picture, int from, int to, bool stretched, Over over) {
  constexpr int SIDE = BOARD_PICTURE_SIDE, SCALE = BOARD_PICTURE_SCALE, ROWS = BOARD_PICTURE_BAND_ROWS;
  const int top = boardPictureBandTop(from, stretched), height = boardPictureBandTop(to, stretched) - top;
  if (!stretched) {
    constexpr int W = BOARD_FRAME_PICTURE;
    push(BOARD_FRAME_W, top, W, height, [=](uint16_t *out, int row, int rows) {
      const uint16_t *src = picture + (size_t)(from * ROWS + row / SCALE) * SIDE;
      for (int y = top + row; rows > 0; rows -= SCALE, y += SCALE, src += SIDE, out += SCALE * W) {
        for (int x = 0; x < SIDE; x++)
          out[3 * x] = out[3 * x + 1] = out[3 * x + 2] = boardHighFirst(src[x]);
        memcpy(out + W, out, W * 2);
        memcpy(out + 2 * W, out, W * 2);
        for (int k = 0; k < SCALE; k++)
          over(out + k * W, BOARD_FRAME_W, y + k, W);
      }
    }, SCALE);
    return;
  }
  constexpr int W = BOARD_FRAME_W + BOARD_FRAME_PICTURE + BOARD_FRAME_W;
  push(0, top, W, height, [=](uint16_t *out, int row, int rows) {
    static const uint8_t SOURCE[BOARD_STRETCH_ROWS] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7};
    int before = -1;  // the picture's row that the row above this one shows
    for (int y = top + row; rows > 0; rows--, y++, out += W) {
      const int source = y / BOARD_STRETCH_ROWS * 2 * ROWS + SOURCE[y % BOARD_STRETCH_ROWS];
      if (source == before) {
        memcpy(out, out - W, W * 2);
      } else {
        uint16_t *o = out;
        for (const uint16_t *src = picture + (size_t)source * SIDE, *end = src + SIDE; src < end; src += 4, o += 15) {
          o[0] = o[1] = o[2] = o[3] = boardHighFirst(src[0]);
          o[4] = o[5] = o[6] = o[7] = boardHighFirst(src[1]);
          o[8] = o[9] = o[10] = o[11] = boardHighFirst(src[2]);
          o[12] = o[13] = o[14] = boardHighFirst(src[3]);
        }
        before = source;
      }
      if (over(out, 0, y, W))
        before = -1;  // what was laid over it is not for the next row
    }
  }, 1);
}

// ---- in the direction of the panel's refresh (board_pace.h) ---------------------------------------------------------------------------------
// The picture goes out column by column then, and its 32 bands are bands of columns: four of a game's pixels wide, twelve of the panel's (15
// stretched). A bit for each in a uint32_t, bit 0 the first four columns.
constexpr uint32_t BOARD_PICTURE_ALL = ~0u;
constexpr uint32_t boardPictureBandsAt(int x0, int x1, bool stretched) {  // the bands on the panel's columns [x0, x1)
  const int start = stretched ? 0 : BOARD_FRAME_W, wide = stretched ? BOARD_STRETCH_ROWS / 2 : BOARD_PICTURE_BAND_ROWS * BOARD_PICTURE_SCALE;
  uint32_t bands = 0;
  for (int g = 0; g < BOARD_PICTURE_BANDS; g++) {
    if (start + g * wide < x1 && start + (g + 1) * wide > x0)
      bands |= 1u << g;
  }
  return bands;
}
constexpr uint32_t BOARD_PICTURE_METER_BANDS = boardPictureBandsAt(BOARD_METER_X, BOARD_METER_X + BOARD_METER_W, true);  // stretched, the battery icon lies on them

// Where a picture's pixels are: the one in column x and row y at pixels[x * across + y * down].
struct BoardPictureView {
  const uint16_t *pixels;
  int across, down;
};

// Which bands of a picture changed, for one that lies in the chip's own memory: a number for each band, another whenever something in it looks
// different, and nothing else is kept.
class BoardPictureBands {
 public:
  bool black = false;  // the last picture was black all over
  uint32_t changed(const uint16_t *picture) {
    uint32_t a[BOARD_PICTURE_BANDS], b[BOARD_PICTURE_BANDS], any = 0, bands = 0;
    for (int g = 0; g < BOARD_PICTURE_BANDS; g++)
      a[g] = 2166136261u, b[g] = 40503;
    const uint32_t *p = (const uint32_t *)picture;
    for (int y = 0; y < BOARD_PICTURE_SIDE; y++) {
      for (int g = 0; g < BOARD_PICTURE_BANDS; g++, p += 2) {
        any |= p[0] | p[1];
        a[g] = (a[g] ^ p[0]) * 16777619u;
        b[g] = (b[g] ^ p[1]) * 2654435761u;
      }
    }
    for (int g = 0; g < BOARD_PICTURE_BANDS; g++) {
      const uint32_t look = a[g] ^ (b[g] << 7 | b[g] >> 25);
      if (look != looks[g])
        bands |= 1u << g;
      looks[g] = look;
    }
    black = !any;
    return bands;
  }

 private:
  uint32_t looks[BOARD_PICTURE_BANDS] = {};
};

// A picture turned by a quarter, its columns one after the other, for one that lies in the slow memory (PSRAM): read column by column where
// it is, it would have to come through the cache that both cores share up to eight times. It is what the panel shows, so taking the next
// picture also tells what changed.
class BoardTurnedPicture {
 public:
  bool begin(int side) {  // 128: a game's own picture; 384: one already drawn three times its size
    this->side = side;
    if (!turned)
      turned = (uint16_t *)heap_caps_calloc((size_t)(side + SPARE) * side, 2, MALLOC_CAP_SPIRAM);
    return turned;
  }
  void end() {
    free(turned);
    turned = nullptr;
  }
  bool there() const { return turned; }
  BoardPictureView view() const { return {turned, side + SPARE, 1}; }
  // Rows [y0, y0 + rows) of the next picture, in fours; a row begins `stride` pixels after the one before. Returns the bands in which something changed.
  uint32_t take(const uint16_t *pixels, int stride, int y0, int rows) {
    uint32_t bands = 0;
    const int blocks = side / 4 / BOARD_PICTURE_BANDS;  // four pixels square, in the width of a band
    for (int y = y0; y < y0 + rows; y += 4, pixels += 4 * stride) {
      const uint32_t *r0 = (const uint32_t *)pixels, *r1 = (const uint32_t *)(pixels + stride), *r2 = (const uint32_t *)(pixels + 2 * stride),
                     *r3 = (const uint32_t *)(pixels + 3 * stride);
      uint32_t *to = (uint32_t *)(turned + y);
      const int next = (side + SPARE) / 2;  // a column, in words
      for (int g = 0; g < BOARD_PICTURE_BANDS; g++) {
        uint32_t differs = 0;
        for (int k = 0; k < 2 * blocks; k++, r0++, r1++, r2++, r3++, to += 2 * next) {  // two columns at a time
          const uint32_t a = *r0, b = *r1, c = *r2, d = *r3;
          const uint32_t first = (a & 0xffff) | b << 16, below = (c & 0xffff) | d << 16;
          const uint32_t second = a >> 16 | (b & 0xffff0000), belowIt = c >> 16 | (d & 0xffff0000);
          const uint32_t differ = (to[0] ^ first) | (to[1] ^ below) | (to[next] ^ second) | (to[next + 1] ^ belowIt);
          if (differ) {
            to[0] = first, to[1] = below, to[next] = second, to[next + 1] = belowIt;
            differs |= differ;
          }
        }
        if (differs)
          bands |= 1u << g;
      }
    }
    return bands;
  }

 private:
  // Between a column and the next: so the columns begin 9 or 25 lines of the cache apart, and it can hold the same few rows of all of them at
  // once. At 8 or 24 they would share 16 of its 128 places and push each other out.
  static constexpr int SPARE = 16;
  uint16_t *turned = nullptr;
  int side = 0;
};

// Stretched, 15 of the panel's columns show the picture's columns [x, x + SIDE / 32), and 30 of its rows two such steps downwards: as the ways above have it.
template <int SIDE>
struct BoardStretch;
template <>
struct BoardStretch<128> {
  static constexpr uint8_t COLUMN[15] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3};
  static constexpr uint8_t ROW[30] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7};
};
template <>
struct BoardStretch<384> {
  static constexpr uint8_t COLUMN[15] = {0, 0, 1, 2, 3, 4, 4, 5, 6, 7, 8, 8, 9, 10, 11};
  static constexpr uint8_t ROW[30] = {0, 0, 1, 2, 3, 3, 4, 5, 6, 6, 7, 8, 9, 9, 10, 11, 12, 12, 13, 14, 15, 16, 17, 18, 18, 19, 20, 21, 22, 23};
};

// Not stretched: a pixel of the picture is SCALE of the panel's.
template <int SCALE>
struct BoardTimes;
template <>
struct BoardTimes<1> {
  static constexpr uint8_t ROW[2] = {0, 1};
};
template <>
struct BoardTimes<3> {
  static constexpr uint8_t ROW[6] = {0, 0, 0, 1, 1, 1};
};

#ifdef TAMA_BOARD_LCD154
#include "board_picture_lcd154.h"
#else
// One of the panel's lines out of a column of the picture, whose SIDE pixels lie `down` apart. As ROW has it, but nothing is looked up in it while the app
// runs: the compiler makes a row of instructions of it, and two of the panel's pixels are written at once. A line has 34 us in all (board_pace.h).
template <int SIDE, class Rows, class Colour, size_t... K, size_t... W>
static inline void boardLineOf(uint32_t *out, const uint16_t *src, int down, Colour colour, std::index_sequence<K...>, std::index_sequence<W...>) {
  for (int left = SIDE; left > 0; left -= sizeof...(K), src += down, out += sizeof...(W)) {
    const uint32_t c[] = {colour(*(K ? src += down : src))...};
    ((out[W] = c[Rows::ROW[2 * W]] | c[Rows::ROW[2 * W + 1]] << 16), ...);
  }
}
template <int SIDE, class Rows, class Colour>
static inline void boardLine(uint16_t *out, const uint16_t *src, int down, Colour colour) {
  constexpr size_t DOTS = sizeof Rows::ROW, PIXELS = Rows::ROW[DOTS - 1] + 1;
  static_assert(DOTS % 2 == 0 && SIDE % PIXELS == 0, "two of the panel's pixels at a time");
  boardLineOf<SIDE, Rows>((uint32_t *)out, src, down, colour, std::make_index_sequence<PIXELS>(), std::make_index_sequence<DOTS / 2>());
}

// Sends the bands whose bit is set in `bands`, in the refresh's order and at its pace. SIDE is the picture's, 128 or 384.
// `over(column, x, y0)` may lay something over the panel's column x, whose pixels from row y0 on are `column`, the high byte first; it says whether it did.
// `colour(c)` makes the panel's pixel of one of the picture's.
// Returns by how many microseconds the latest piece was behind its turn (board_pace.h). `rest()` is what else wants looking at now and then, the keys
// and the touch screen: before the first piece, and in a gap that is long enough, but not between two pieces: 1 ms there is seen as a seam.
// `overEnd`: from this row of the panel on `over` lays nothing over the picture. Only the 1.54 asks (it goes by rows).
#ifndef BOARD_PICTURE_TRACE
#define BOARD_PICTURE_TRACE(step, line)  // a test build looks at the times here
#endif
template <int SIDE, class Over, class Rest, class Colour>
int boardPictureColumns(BoardPanel *panel, spi_device_handle_t device, uint16_t *band, size_t bandBytes, BoardPictureView picture, uint32_t bands, bool stretched,
                        Over over, Rest rest, Colour colour, int = LCD_HEIGHT) {
  constexpr int BANDS = BOARD_PICTURE_BANDS, SCALE = BOARD_FRAME_PICTURE / SIDE, WIDE = SIDE / BANDS;  // WIDE: a band's columns of the picture
  constexpr int LINES = BOARD_FRAME_PICTURE / BANDS, STRETCHED = BOARD_STRETCH_ROWS / 2;               // ... and the panel's
  const bool fromRight = panel->linesFromRight();
  const int dot = stretched ? 0 : BOARD_FRAME_W, dots = stretched ? LCD_HEIGHT : BOARD_FRAME_PICTURE;
  BoardLines out(panel, device, band, bandBytes);
  const int most = min((int)(out.pixels() / dots), BoardPace::PIECE_LINES), piece = stretched ? most : most / SCALE * SCALE;
  constexpr int SETTING_OUT_LINES = 11;  // what a run needs before its first piece can go: 0.3 ms at most
  const auto wanted = [=](int i) { return bands >> (fromRight ? BANDS - 1 - i : i) & 1; };  // the i-th band the refresh comes to
  BoardPace pace;
  bool begun = false;
  int late = 0;
  for (int i = 0, to; i < BANDS; i = to) {
    for (to = i; to < BANDS && wanted(to); to++)
      ;
    if (to == i) {
      to++;
      continue;
    }
    // the lines of these bands: the same ones whichever way round the screen is; even, stretched too, where a band is 15 wide
    const int from = stretched ? i * STRETCHED & ~1 : BOARD_FRAME_W + i * LINES;
    const int end = stretched ? (to * STRETCHED + 1) & ~1 : BOARD_FRAME_W + to * LINES;
    if (begun)
      pace.wait(from - SETTING_OUT_LINES, rest);
    else
      rest();
    out.begin(dot, from, dots, end - from);
    for (int l = from, n; l < end; l += n) {
      n = min(piece, end - l);
      uint16_t *o = out.room();
      BOARD_PICTURE_TRACE(0, l);
      int before = -1;  // the picture's column that the line before this one shows
      for (int k = 0; k < n; k++, o += dots) {
        const int x = fromRight ? LCD_WIDTH - 1 - (l + k) : l + k;
        const int source = stretched ? x / STRETCHED * WIDE + BoardStretch<SIDE>::COLUMN[x % STRETCHED] : (x - BOARD_FRAME_W) / SCALE;
        if (source == before) {
          memcpy(o, o - dots, (size_t)dots * 2);
        } else {
          const uint16_t *const src = picture.pixels + source * picture.across;
          if (stretched)
            boardLine<SIDE, BoardStretch<SIDE>>(o, src, picture.down, colour);
          else
            boardLine<SIDE, BoardTimes<SCALE>>(o, src, picture.down, colour);
          before = source;
        }
        if (over(o, x, dot))
          before = -1;  // what was laid over it is not for the next line
      }
      if (!begun)
        pace.begin(l);
      begun = true;
      BOARD_PICTURE_TRACE(1, l);
      late = max(late, pace.wait(l, rest));
      BOARD_PICTURE_TRACE(2, l);
      out.send((size_t)n * dots);
      BOARD_PICTURE_TRACE(3, l);
    }
    out.end();
  }
  return late;
}
#endif
