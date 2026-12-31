// The Replay mod's two halves that need nothing of the board (board_replay.cpp has the rest, and the PC tests run exactly this file):
//
//   ReplayRing   the last seconds of a picture, as what changed from one to the next
//   ReplayGif    a piece of them as an animated GIF, 384 x 384 like the screenshots
//
// A picture is a row of 16-bit cells: a colour game's 128 x 128 RGB565 pixels, or the shades of an LCD game's dots and icons.
#pragma once
#include <stdint.h>
#include <string.h>

// ---- the last seconds -----------------------------------------------------------------------------------------------------------------
// `base` is the picture as it was before the oldest change still kept, `last` the newest one. The changes in between lie in a ring of 16-bit
// words, one record for each picture: its length, the milliseconds since the one before, and then pieces: so many cells as they were, so many
// of one colour, or so many colours one by one. Those take a byte each where they have been seen lately: a place in `seen`, which the reader
// fills in the same way, as it goes through every record too. That halves a game's dithered pictures. When there is no room for the next record the oldest is put into `base`, so there is always a
// whole picture to start from. Whoever makes the GIF takes the records out in the same way (`locked`): recording goes on meanwhile, and waits
// when the ring is full. Nothing is lost by that: the next record is made against `last`, whatever was missed in between.
//
// One task writes and one reads: `head` belongs to the first, `tail` and `base` to the second (to the first while it is not locked).
class ReplayRing {
 public:
  // `memory` holds 2 * cells + MORE + ringWords words.
  static constexpr int MORE = 2 * 256;
  void begin(uint16_t *memory, uint32_t ringWords, int cells) {
    base = memory;
    last = memory + cells;
    seen = last + cells;
    readSeen = seen + 256;
    ring = seen + MORE;
    room = ringWords;
    this->cells = cells;
    memset(memory, 0, ((size_t)cells * 2 + MORE) * 2);
    head = tail = 0;
    headMs = baseMs = 0;
    empty = true;
    locked = false;
  }
  bool there() const { return ring; }
  void end() { ring = nullptr; }

  // ---- recording: open(), then skip() and put() from the first cell on, then close()
  // `changed`: at most so many cells will be put, in so many pieces. False: no room now (a GIF is being made), try again later.
  bool open(uint32_t ms, int changed, int pieces) {
    const uint32_t need = 2 + changed + 2 * pieces;
    while (left() < need) {
      if (locked || tail == head)
        return false;
      drop();
    }
    at = head;
    openMs = ms;
    put16(0);
    const uint32_t since = empty ? 0 : ms - headMs;
    put16(since > 0xFFFF ? 0xFFFF : since);
    words = 0;
    same = 0;
    cell = 0;
    return true;
  }
  void skip(int n) {
    same += n;
    cell += n;
  }
  void put(const uint16_t *now, int n) {
    uint16_t *old = last + cell;
    cell += n;
    uint32_t loose = NONE;  // where the count of the loose colours being added to stands
    bool bytes = false;     // ... and whether they are bytes
    for (int i = 0; i < n;) {
      const uint16_t c = now[i];
      if (c == old[i]) {
        int k = i + 1;
        while (k < n && now[k] == old[k])
          k++;
        if (k - i > 1 || k == n || loose == NONE) {
          same += k - i;
          loose = NONE;
          i = k;
          continue;
        }
      }
      if (i + 2 < n && now[i + 1] == c && now[i + 2] == c) {
        int k = i + 3;
        while (k < n && now[k] == c)
          k++;
        unchanged();
        add(RUN | (k - i));
        add(c);
        loose = NONE;
        for (; i < k; i++)
          old[i] = c;
        continue;
      }
      const uint8_t where = placeOf(c);
      // Bytes from the fourth in a row on that would be one: so no picture takes more than a word for a cell.
      const bool byte = loose != NONE && bytes ? seen[where] == c : i + 3 < n && known(c) && known(now[i + 1]) && known(now[i + 2]) && known(now[i + 3]);
      if (loose == NONE || byte != bytes) {
        unchanged();
        loose = at;
        bytes = byte;
        add(byte ? BYTES : LOOSE);
      }
      const int have = ring[loose]++ & COUNT;
      if (!byte)
        add(seen[where] = c);
      else if (have & 1)
        ring[at ? at - 1 : room - 1] |= where << 8;
      else
        add(where);
      old[i++] = c;
    }
  }
  void close() {
    if (!words)  // nothing had changed
      return;
    ring[head] = (uint16_t)words;
    headMs = openMs;
    if (empty)
      baseMs = headMs;
    empty = false;
    __sync_synchronize();
    head = at;
  }
  uint32_t newestMs() const { return headMs; }

  // ---- reading, by whoever holds the lock (or the recording itself, to make room)
  volatile bool locked = false;
  uint16_t *base = nullptr;  // the picture at baseMs
  uint32_t baseMs = 0;
  bool more() const { return tail != head; }
  uint32_t nextMs() const { return baseMs + ring[next(tail)]; }  // only when more()
  // The next record into `base`; changed(first cell, how many) for every piece that is new.
  template <class Changed>
  void take(Changed changed) {
    uint32_t p = tail;
    int left = ring[p];
    baseMs += ring[p = next(p)];
    p = next(p);
    uint16_t *to = base;
    while (left > 0) {
      const uint16_t piece = ring[p];
      const int n = piece & COUNT, kind = piece & ~COUNT;
      p = next(p);
      left--;
      if (kind == RUN) {
        const uint16_t c = ring[p];
        p = next(p);
        left--;
        for (int i = 0; i < n; i++)
          to[i] = c;
        changed((int)(to - base), n);
      } else if (kind == LOOSE) {
        for (int i = 0; i < n; i++, p = next(p)) {
          const uint16_t c = ring[p];
          to[i] = readSeen[placeOf(c)] = c;
        }
        left -= n;
        changed((int)(to - base), n);
      } else if (kind == BYTES) {
        for (int i = 0; i < n; i += 2, p = next(p), left--) {
          const uint16_t two = ring[p];
          to[i] = readSeen[two & 255];
          if (i + 1 < n)
            to[i + 1] = readSeen[two >> 8];
        }
        changed((int)(to - base), n);
      }
      to += n;
    }
    __sync_synchronize();
    tail = p;
  }
  uint32_t usedWords() const { return head >= tail ? head - tail : head + room - tail; }

 private:
  static constexpr uint16_t RUN = 0x8000, LOOSE = 0x4000, BYTES = 0xC000, COUNT = 0x3FFF;  // none of them: as they were
  static constexpr uint32_t NONE = 0xFFFFFFFF;
  uint16_t *last = nullptr, *ring = nullptr;
  uint32_t room = 0, at = 0, words = 0, headMs = 0, openMs = 0;
  volatile uint32_t head = 0, tail = 0;
  int cells = 0, same = 0, cell = 0;
  uint16_t *seen = nullptr, *readSeen = nullptr;  // 256 each: the last colour for each place, as written and as read
  bool empty = true;

  static uint8_t placeOf(uint16_t c) { return (uint8_t)((c * 0x9E3Bu) >> 8); }
  bool known(uint16_t c) const { return seen[placeOf(c)] == c; }
  uint32_t next(uint32_t p) const { return p + 1 == room ? 0 : p + 1; }
  uint32_t left() const { return room - 1 - usedWords(); }
  void put16(uint16_t v) {
    ring[at] = v;
    at = next(at);
  }
  void add(uint16_t v) {
    put16(v);
    words++;
  }
  void unchanged() {
    if (same)
      add((uint16_t)same);
    same = 0;
  }
  void drop() {
    take([](int, int) {});
  }
};

// ---- the GIF --------------------------------------------------------------------------------------------------------------------------
constexpr int REPLAY_SIDE = 384, REPLAY_GAME_SIDE = 128;

// Its working memory, only there while one is made.
struct ReplayGifWork {
  static constexpr int CODES = 4096;
  uint32_t codes[CODES];                             // LZW: what follows a code, looked up by both
  uint8_t dots[REPLAY_GAME_SIDE * REPLAY_GAME_SIDE];  // a colour game: the picture's changed pixels as numbers of `palette`, 0 = unchanged
  uint16_t palette[256];
  uint16_t looked[512];                              // which colour has which number: looked up by the colour
  uint8_t number[512];
  uint8_t line[REPLAY_SIDE];
};

// How an LCD game looks on the panel. A cell is a shade (0..3): first the dots, row by row, then the icons.
struct ReplayLcd {
  int w, h, dot;           // its dots, and the size of one on the panel
  int icons, perRow;       // half of them above, half below
  int iconLeft, iconPitch, iconTop, iconBottom;
  const uint8_t *(*iconRow)(int icon, int row);  // 48 x 48, two bits a pixel, the leftmost in the top bits
  static constexpr int OWN = 25, FACE_MOST = 20;
  // 0..3 the shades, 4 the lines between the dots, 5.. icons: for each of the four shades three strengths, 17.. the soft edges. With a face:
  // its colours, and then for each of those an icon's soft edge on it, two strengths of the icon that is off and two of the one that is on
  uint16_t colours[OWN + 5 * FACE_MOST];
  enum Look : uint8_t { LINES, SOFT, CLEAN } look;
  int gap;                 // LINES: how wide they are
  // The Uratama: a picture of its own on the glass, 384 x 384, that shows wherever there is no dot. Of FACE_MOST colours at the most.
  const uint16_t *face;
  int faceColours;
  // Finds them. `blend(under, ink, 0..16)`: the ink on the glass.
  template <class Blend>
  void useFace(const uint16_t *picture, Blend blend) {
    face = picture;
    faceColours = 0;
    for (int i = 0; i < REPLAY_SIDE * REPLAY_SIDE; i++)
      if ((i == 0 || picture[i] != picture[i - 1]) && faceColours < FACE_MOST && faceNumber(picture[i]) < 0)
        colours[OWN + faceColours++] = picture[i];
    for (int f = 0; f < faceColours; f++)
      for (int k = 0; k < 4; k++)
        colours[OWN + faceColours + 4 * f + k] = blend(colours[OWN + f], colours[k < 2 ? 7 : 16], k & 1 ? 11 : 5);
  }
  int faceNumber(uint16_t c) const {
    for (int f = 0; f < faceColours; f++)
      if (colours[OWN + f] == c)
        return f;
    return -1;
  }
  int colourCount() const { return OWN + 5 * faceColours; }
  int bits() const { return face ? 7 : 5; }  // (FACE_MOST: 125 colours)
  int top() const { return (REPLAY_SIDE - h * dot) / 2; }
  int left() const { return (REPLAY_SIDE - w * dot) / 2; }
};

// `Out` takes the bytes: bool write(const uint8_t *, int), false: give up; and rest(), called often: the place to let others run.
template <class Out>
class ReplayGif {
 public:
  ReplayGif(Out &out, ReplayGifWork &work) : out(out), work(work) {}

  // From `fromMs` to `toMs` of a colour game. `turned`: the ring's picture lies column by column. `colour(c)`: the game's colour as RGB565.
  template <class Colour>
  bool colourGame(ReplayRing &ring, uint32_t fromMs, uint32_t toMs, bool turned, Colour colour) {
    constexpr int SIDE = REPLAY_GAME_SIDE;
    start(ring, fromMs, nullptr, 0, 0);
    memset(work.dots, 0, sizeof work.dots);
    newColours();
    const auto dots = [&](int first, int n) {
      for (int i = first; i < first + n; i++) {
        const int line = i / SIDE, place = i % SIDE, x = turned ? line : place, y = turned ? place : line;
        work.dots[y * SIDE + x] = numberOf(colour(ring.base[i]));
        note(x, y, 1, 1);
      }
    };
    dots(0, SIDE * SIDE);
    return frames(ring, toMs, dots, [&] {
      int bits = 2;
      while ((1 << bits) < used)
        bits++;
      picture(x0 * 3, y0 * 3, (x1 - x0) * 3, (y1 - y0) * 3, bits, true);
      for (int y = y0; y < y1; y++) {
        const uint8_t *from = work.dots + y * SIDE;
        for (int k = 0; k < 3; k++)
          for (int x = x0; x < x1; x++) {
            code(from[x]);
            code(from[x]);
            code(from[x]);
          }
        memset(work.dots + y * SIDE + x0, 0, x1 - x0);
        out.rest();
      }
      newColours();
    });
  }

  bool lcdGame(ReplayRing &ring, uint32_t fromMs, uint32_t toMs, const ReplayLcd &lcd) {
    start(ring, fromMs, lcd.colours, lcd.colourCount(), lcd.bits());
    note(0, 0, REPLAY_SIDE, REPLAY_SIDE);
    const auto dots = [&](int first, int n) {
      for (int i = first; i < first + n; i++) {
        const int icon = i - lcd.w * lcd.h;
        if (icon < 0)
          note(lcd.left() + i % lcd.w * lcd.dot, lcd.top() + i / lcd.w * lcd.dot, lcd.dot, lcd.dot);
        else
          note(lcd.iconLeft + icon % lcd.perRow * lcd.iconPitch, icon < lcd.perRow ? lcd.iconTop : lcd.iconBottom, ICON, ICON);
      }
    };
    return frames(ring, toMs, dots, [&] {
      picture(x0, y0, x1 - x0, y1 - y0, lcd.bits(), false);
      for (int y = y0; y < y1; y++) {
        lcdLine(ring.base, lcd, y);
        for (int x = x0; x < x1; x++)
          code(work.line[x]);
        out.rest();
      }
    });
  }

  int framesMade = 0;
  uint32_t bytes = 0;

 private:
  static constexpr int ICON = 48;
  Out &out;
  ReplayGifWork &work;
  bool ok = true;
  uint32_t startMs = 0, shownCs = 0;
  int x0, y0, x1, y1;  // the part of the picture that changed

  void nothing() { x0 = y0 = 1 << 20, x1 = y1 = 0; }
  void note(int x, int y, int w, int h) {
    if (x < x0) x0 = x;
    if (y < y0) y0 = y;
    if (x + w > x1) x1 = x + w;
    if (y + h > y1) y1 = y + h;
  }

  void write(const uint8_t *data, int n) {
    ok = ok && out.write(data, n);
    bytes += n;
  }
  static uint8_t *colourTo(uint8_t *to, uint16_t c) {
    const int r = c >> 11, g = c >> 5 & 63, b = c & 31;
    *to++ = (uint8_t)(r << 3 | r >> 2);
    *to++ = (uint8_t)(g << 2 | g >> 4);
    *to++ = (uint8_t)(b << 3 | b >> 2);
    return to;
  }
  void colours(const uint16_t *list, int have, int bits) {
    uint8_t rgb[3 * 32];
    for (int i = 0; i < 1 << bits; i += 32) {
      uint8_t *to = rgb;
      const int n = 1 << bits < 32 ? 1 << bits : 32;
      for (int k = i; k < i + n; k++)
        to = colourTo(to, k < have ? list[k] : 0);
      write(rgb, (int)(to - rgb));
    }
  }

  void start(ReplayRing &ring, uint32_t fromMs, const uint16_t *shared, int sharedCount, int bits) {
    bool any = false;
    while (ring.more() && (ring.nextMs() <= fromMs || (!any && ring.nextMs() == ring.baseMs))) {  // (the very first picture is where it starts)
      ring.take([](int, int) {});
      any = true;
      out.rest();
    }
    startMs = ring.baseMs > fromMs ? ring.baseMs : fromMs;
    shownCs = 0;
    nothing();
    const uint8_t head[13] = {'G', 'I', 'F', '8', '9', 'a', REPLAY_SIDE & 255, REPLAY_SIDE >> 8, REPLAY_SIDE & 255, REPLAY_SIDE >> 8,
                              (uint8_t)(shared ? 0xF0 | (bits - 1) : 0x70), 0, 0};
    write(head, sizeof head);
    if (shared)
      colours(shared, sharedCount, bits);
    static const uint8_t AGAIN[19] = {0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, 0, 0, 0};  // for ever
    write(AGAIN, sizeof AGAIN);
  }

  // The picture there is, then one for each record up to `toMs`. A GIF says beforehand how long a picture stays: until the next one.
  template <class Dots, class Send>
  bool frames(ReplayRing &ring, uint32_t toMs, Dots dots, Send send) {
    for (bool on = true; on && ok;) {
      on = ring.more() && ring.nextMs() <= toMs;
      const uint32_t until = on ? ring.nextMs() : toMs;
      uint32_t stays = (int32_t)(until - startMs) > 0 ? (until - startMs + 5) / 10 : 0;
      stays = stays > shownCs + 2 ? stays - shownCs : 2;  // (browsers take less than 2 hundredths for 10)
      if (stays > 0xFFFF)
        stays = 0xFFFF;
      shownCs += stays;
      const uint8_t control[8] = {0x21, 0xF9, 4, (uint8_t)(clear ? 0x05 : 0x04), (uint8_t)stays, (uint8_t)(stays >> 8), 0, 0};
      write(control, sizeof control);
      send();
      finish();
      framesMade++;
      nothing();
      if (on)
        ring.take(dots);
    }
    const uint8_t end = 0x3B;
    write(&end, 1);
    return ok;
  }

  // ---- the colours of one picture of a colour game: its own list, number 0 for what stays as it was. A game shows some dozens at a time; for
  // more than 255 the nearest ones become one, a bit of blue, green and red after the other
  bool clear = false;
  int used = 1;
  uint16_t mask = 0xFFFF;
  int coarser = 0;
  void newColours() {
    clear = true;
    used = 1;
    mask = 0xFFFF;
    coarser = 0;
    work.palette[0] = 0;
    memset(work.number, 0, sizeof work.number);
  }
  int place(uint16_t key) const {  // of a colour in the lookup, or where it goes
    int at = (key * 0x9E3Bu >> 7) & 511;
    while (work.number[at] && work.looked[at] != key)
      at = (at + 1) & 511;
    return at;
  }
  uint8_t numberOf(uint16_t c) {
    for (;;) {
      const int at = place(c & mask);
      if (work.number[at])
        return work.number[at];
      if (used < 256) {
        work.looked[at] = c & mask;
        work.palette[used] = c;
        return work.number[at] = (uint8_t)used++;
      }
      static constexpr uint16_t BITS[] = {1, 0x20, 0x800, 2, 0x40, 0x1000, 4, 0x80, 0x2000, 8};
      mask &= ~BITS[coarser++];
      uint8_t now[256] = {0};
      const int before = used;
      used = 1;
      memset(work.number, 0, sizeof work.number);
      for (int i = 1; i < before; i++) {
        const uint16_t was = work.palette[i];
        const int to = place(was & mask);
        if (!work.number[to]) {
          work.looked[to] = was & mask;
          work.palette[used] = was;
          work.number[to] = (uint8_t)used++;
        }
        now[i] = work.number[to];
      }
      for (uint8_t &dot : work.dots)
        dot = now[dot];
    }
  }

  // ---- one line of an LCD game's picture
  void lcdLine(const uint16_t *cells, const ReplayLcd &lcd, int y) {
    uint8_t *line = work.line;
    memset(line, 0, REPLAY_SIDE);
    if (lcd.face) {
      const uint16_t *from = lcd.face + y * REPLAY_SIDE;
      for (int x = 0, f = 0; x < REPLAY_SIDE; x++) {
        if (x == 0 || from[x] != from[x - 1])
          f = lcd.faceNumber(from[x]);
        line[x] = (uint8_t)(ReplayLcd::OWN + (f < 0 ? 0 : f));
      }
    }
    const int row = y - lcd.top();
    if (row >= 0 && row < lcd.h * lcd.dot) {
      const uint16_t *shades = cells + row / lcd.dot * lcd.w;
      const int in = row % lcd.dot, before = lcd.gap / 2, after = lcd.dot - (lcd.gap - before), end = lcd.dot - 1;
      uint8_t *to = line + lcd.left();
      for (int i = 0; i < lcd.w; i++) {
        const uint8_t shade = shades[i] & 3;
        if (lcd.face) {  // dots with a line of one pixel between them, and nothing where none is on
          if (shade && in != end)
            memset(to, shade, lcd.dot - 1);
          to += lcd.dot;
          continue;
        }
        for (int k = 0; k < lcd.dot; k++) {
          if (lcd.look == ReplayLcd::LINES)
            *to++ = in < before || in >= after || k < before || k >= after ? 4 : shade;
          else if (lcd.look == ReplayLcd::SOFT && (in == end || k == end))
            *to++ = (in == end && k == end ? 21 : 17) + shade;
          else
            *to++ = shade;
        }
      }
      return;
    }
    for (int half = 0; half < 2; half++) {
      const int in = y - (half ? lcd.iconBottom : lcd.iconTop);
      if (in < 0 || in >= ICON)
        continue;
      for (int i = 0; i < lcd.perRow; i++) {
        const int icon = half * lcd.perRow + i;
        if (icon >= lcd.icons)
          break;
        const uint8_t *art = lcd.iconRow(icon, in);
        const int shade = cells[lcd.w * lcd.h + icon] & 3;
        uint8_t *to = line + lcd.iconLeft + i * lcd.iconPitch;
        for (int x = 0; x < ICON; x++) {
          const int strength = art[x >> 2] >> (6 - 2 * (x & 3)) & 3;
          if (strength && strength < 3 && lcd.face)
            to[x] = (uint8_t)(ReplayLcd::OWN + lcd.faceColours + 4 * (to[x] - ReplayLcd::OWN) + (shade ? 2 : 0) + strength - 1);
          else if (strength)
            to[x] = (uint8_t)(5 + 3 * shade + strength - 1);
        }
      }
    }
  }

  // ---- the picture's data: LZW, in blocks of 255 bytes at the most
  uint8_t block[256];
  int blockLen, size, first, nextCode, prefix;
  uint32_t bitsNow;
  int bitCount;

  void picture(int x, int y, int w, int h, int bits, bool own) {
    const uint8_t head[10] = {0x2C, (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y, (uint8_t)(y >> 8), (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8),
                              (uint8_t)(own ? 0x80 | (bits - 1) : 0)};
    write(head, sizeof head);
    if (own)
      colours(work.palette, used, bits);
    const uint8_t least = (uint8_t)bits;
    write(&least, 1);
    first = 1 << bits;
    blockLen = 0;
    bitsNow = 0;
    bitCount = 0;
    prefix = -1;
    size = bits + 1;
    again();
  }
  void again() {
    send(first);
    memset(work.codes, 0xFF, sizeof work.codes);
    nextCode = first + 2;
    size = 1;
    while ((1 << size) < first * 2)
      size++;
  }
  void send(int c) {
    bitsNow |= (uint32_t)c << bitCount;
    bitCount += size;
    while (bitCount >= 8) {
      block[++blockLen] = (uint8_t)bitsNow;
      bitsNow >>= 8;
      bitCount -= 8;
      if (blockLen == 255)
        sendBlock();
    }
  }
  void sendBlock() {
    if (!blockLen)
      return;
    block[0] = (uint8_t)blockLen;
    write(block, blockLen + 1);
    blockLen = 0;
  }
  inline void code(uint8_t dot) {
    if (prefix < 0) {
      prefix = dot;
      return;
    }
    const uint32_t key = (uint32_t)prefix << 8 | dot;
    uint32_t at = (key * 2654435761u) >> 20;
    for (uint32_t there; (there = work.codes[at]) != 0xFFFFFFFF; at = (at + 1) & (ReplayGifWork::CODES - 1)) {
      if (there >> 12 == key) {
        prefix = there & 0xFFF;
        return;
      }
    }
    send(prefix);
    prefix = dot;
    if (nextCode == FULL) {
      again();
      return;
    }
    work.codes[at] = key << 12 | (uint32_t)nextCode;
    if (nextCode == 1 << size)
      size++;
    nextCode++;
  }
  static constexpr int FULL = 3072;  // start again before the lookup gets crowded
  void finish() {
    if (prefix >= 0)
      send(prefix);
    if (nextCode == 1 << size)  // (the reader has made one more code by now)
      size++;
    send(first + 1);
    if (bitCount)
      block[++blockLen] = (uint8_t)bitsNow;
    sendBlock();
    const uint8_t end = 0;
    write(&end, 1);
  }
};
