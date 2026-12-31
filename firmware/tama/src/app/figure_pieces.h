#pragma once
// The figure's ROM as the Tama-Go reads it, a few bytes at a time: out of the last pieces of its file, kept in memory. A figure's games go to
// and fro between several parts of it for every picture: with one piece Chamametchi's claw game read the card up to 490 times a second,
// which is more than a second of reading.
#include <stdint.h>
#include <string.h>

constexpr uint32_t FIGURE_PIECE = 8192;
constexpr int FIGURE_PIECES = 16;

struct FigurePieces {
  uint8_t *memory = nullptr;  // `count` pieces of FIGURE_PIECE bytes
  int count = 0;
  uint32_t reads = 0;  // of the card, since the last look

  void clear() {
    memset(length, 0, sizeof length);
    last = 0;
  }

  // `load(from, into)` reads the piece of the file that begins at `from` and says how many bytes there were. Past the end it is all 0xFF.
  template <class Load>
  void read(uint32_t offset, uint8_t *buffer, uint32_t bytes, Load load) {
    while (bytes) {
      const uint32_t from = offset & ~(FIGURE_PIECE - 1), at = offset - from;
      if (!length[last] || start[last] != from)
        last = find(from, load);
      if (at >= length[last]) {
        memset(buffer, 0xFF, bytes);
        return;
      }
      const uint32_t n = bytes < length[last] - at ? bytes : length[last] - at;
      memcpy(buffer, memory + last * FIGURE_PIECE + at, n);
      buffer += n;
      offset += n;
      bytes -= n;
    }
  }

private:
  uint32_t start[FIGURE_PIECES] = {}, length[FIGURE_PIECES] = {}, used[FIGURE_PIECES] = {}, turn = 0;
  int last = 0;

  // The piece that begins at `from`: one in memory, or the card's in the place of the one not used for longest.
  template <class Load>
  int find(uint32_t from, Load load) {
    int oldest = 0;
    turn++;
    for (int i = 0; i < count; i++) {
      if (length[i] && start[i] == from) {
        used[i] = turn;
        return i;
      }
      if (length[oldest] && (!length[i] || used[i] < used[oldest]))
        oldest = i;
    }
    start[oldest] = from;
    length[oldest] = load(from, memory + oldest * FIGURE_PIECE);
    used[oldest] = turn;
    reads++;
    return oldest;
  }
};
