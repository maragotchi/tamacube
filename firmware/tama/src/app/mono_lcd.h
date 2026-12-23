#pragma once

#include <stdint.h>

// Per-ROM display only. The emulator continues to produce the same four shade indices.
namespace MonoLcd {
enum Mode : uint8_t { Original, Soft, Clean, ModeCount };
constexpr const char *modes[] = {"Original", "Soft LCD", "Clean"};
static_assert(ModeCount == sizeof(modes) / sizeof(modes[0]));
constexpr const char *themes[] = {"Default", "Classic", "Paper", "Pocket", "Light", "Ice", "Sakura"};
constexpr int themeCount = sizeof(themes) / sizeof(themes[0]);
// The two low bits select a mode. A missing or invalid setting uses the
// original grid and palette, without writing anything on startup.
struct Style {
  uint8_t mode = Original, theme = 0;

  uint8_t pack() const { return mode | (theme << 2); }

  static Style unpack(uint8_t value) {
    const uint8_t mode = value & 3, theme = value >> 2;
    if (mode >= ModeCount || theme >= themeCount)
      return {};
    return {mode, theme};
  }
};
inline Style current;

// Theme zero uses Tamacube's own palette. The optional palettes keep all four levels.
inline uint16_t colour(uint8_t theme, int shade) {
  static constexpr uint32_t palettes[][4] = {
      {0xbcc99c, 0x91a475, 0x60744e, 0x2d4132}, {0xf1e6cb, 0xc4af8a, 0x877252, 0x463828},
      {0xe0e3d9, 0xa7afa4, 0x697368, 0x343c37}, {0x83d4c4, 0x56ac9f, 0x307b73, 0x153f3c},
      {0xd5ebef, 0x9bbcbf, 0x607e8c, 0x2a4656}, {0xf2dfe4, 0xcea5ae, 0x966e80, 0x533749}};
  static_assert(sizeof(palettes) / sizeof(palettes[0]) + 1 == themeCount);
  const uint32_t rgb = palettes[theme - 1][shade & 3];
  return ((rgb >> 8) & 0xf800) | ((rgb >> 5) & 0x07e0) | ((rgb >> 3) & 31);
}

// Only the temporary picture and its previous-frame copy carry this encoding.
// High two bits: target shade. Low six bits: displayed density, 0..48.
// A fading dot therefore keeps its own band dirty until it reaches its target.
struct Decay {
  uint32_t lastMs = 0;

  void update(uint8_t *picture, const uint8_t *previous, int count, uint32_t now, bool reset) {
    const uint32_t dt = now - lastMs;
    lastMs = now;
    const unsigned ticks = (dt + 16) / 33;
    for (int i = 0; i < count; ++i) {
      const unsigned shade = picture[i] & 3, target = shade * 16;
      unsigned density = target;
      if (!reset && dt <= 240) {
        const unsigned old = previous[i], level = old & 63;
        if (level > target) {
          // Darkening is immediate. Retain a fifth of the difference on
          // release, then lose half of the remainder per 33 ms frame: a faint
          // trace for about 0.1 s. (A third, then a third per frame, left the
          // last screen readable behind the next for a quarter of a second:
          // the owner, 21 December, "small ghosting effects".)
          unsigned tail = level - target;
          if ((old >> 6) != shade) {
            tail /= 5;
          } else {
            for (unsigned t = 0; t < ticks && tail; ++t)
              tail /= 2;
          }
          density += tail;
        }
      }
      picture[i] = uint8_t((shade << 6) | density);
    }
  }
};

// No tile bitmap per frame. Cache ink and soft edges at each of the 49
// intermediate densities. The seam borrows ink from the dot, not a dark grid.
struct Tiles {
  uint16_t ink[49], edge[49], corner[49];
  int size = 0;
  uint8_t key = 0;
  uint16_t grid = 0;

  void prepare(Style style, int cell, const uint16_t *p, uint16_t (*blend)(uint16_t, uint16_t, int)) {
    if (size == cell && key == style.pack())
      return;
    size = cell;
    key = style.pack();
    grid = blend(p[0], p[1], 3);
    const bool soft = style.mode == Soft;
    const int weight = cell <= 5 ? 6 : cell == 8 ? 9 : 10;
    for (int d = 0; d <= 48; ++d) {
      int s = d / 16;
      ink[d] = d == 48 ? p[3] : blend(p[s], p[s + 1], d % 16);
      edge[d] = soft ? blend(ink[d], p[0], weight) : ink[d];
      corner[d] = soft ? blend(edge[d], p[0], weight) : ink[d];
    }
  }

  // The preview is paused and receives plain shades. Only live Soft LCD
  // frames use the retained densities from Decay.
  void row(uint16_t *dst, const uint8_t *src, int width, int y, bool live = false) const {
    // The preview scales the original 2/8 or 3/12 gap to its smaller cells.
    // The live Original mode still goes through applyPixelGrid.
    const bool original = (key & 3) == Original;
    const int gap = (size + 2) / 4, lo = gap / 2, hi = size - gap + lo;
    const bool last = y == size - 1;
    for (int x = 0; x < width; ++x) {
      const unsigned d = live ? src[x] & 63 : (src[x] & 3) * 16;
      if (original) {
        for (int k = 0; k < size; ++k)
          *dst++ = y < lo || y >= hi || k < lo || k >= hi ? grid : ink[d];
        continue;
      }
      const uint16_t c = last ? edge[d] : ink[d];
      for (int k = 0; k < size - 1; ++k)
        *dst++ = c;
      *dst++ = last ? corner[d] : edge[d];
    }
  }
};
inline Tiles tiles;
}  // namespace MonoLcd
