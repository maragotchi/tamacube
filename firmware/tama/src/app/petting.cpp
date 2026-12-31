#include "petting.h"

#include <esp_heap_caps.h>
#include <esp_random.h>

#include "audio.h"
#include "buttons.h"
#include "core_exports.h"
#include "display.h"
#include "game.h"
#include "replay.h"
#include <TamaBoard.h>
#include <board_serial.h>
#include <board_mods.h>
#include <board_replay.h>

// ==== tuning ==========================================================================================================

// Stroke detection: the finger has to travel this far (screen pixels) before a direction counts, and the same far back
// for a reversal. One reversal = one stroke.
constexpr int STROKE_PX = 22;
constexpr int TAP_MAX_MOVE_PX = 28;
constexpr uint32_t TAP_MAX_MS = 450;
constexpr uint32_t LONG_PRESS_MS = 600;
constexpr uint32_t RUB_WINDOW_MS = 1400;  // reversals this recent count as rubbing
constexpr uint32_t RUB_LAST_REVERSAL_MS = 650;
constexpr int RUB_MIN_REVERSALS = 2;
// The game changes its picture every half second, in the room and in its own close-ups alike (measured on the PC, 2026-12-20: 473 to 538
// ms apart). Everything here moves on that beat too.
constexpr uint32_t BEAT_MS = 500;
constexpr uint32_t POLL_INTERVAL_MS = 20;
constexpr uint32_t TOUCH_WAKE_SETTLE_MS = 150;

// As on the Tamagotchi Smart it stays while it is stroked and grows happier all the while. The time counts with the finger moving, any way
// it likes (sideways, up and down, in circles); a reading without a finger now and then does not matter: the touch chip loses it for a
// moment. One more happiness after 2 to 3 seconds (at random), then every 3.5 seconds: the 4th, after 12.5 to 13.5, is the last of a
// visit. (Until 22 December 5 of them, 2.5 seconds apart: too close together.) Each comes on the next beat.
constexpr uint32_t FIRST_HAPPY_MS = 2000, NEXT_HAPPY_MS = 3500;
constexpr int MOST_HAPPY = 4;
constexpr uint32_t STOPPED_MS = 2000;  // not stroked any more for this long, its reaction not counted: it goes home
constexpr int MOVED_PX = 6;
constexpr uint32_t LIFTED_MS = 120;  // no finger for this long: it has really been lifted
constexpr uint32_t SCENE_IDLE_TIMEOUT_MS = 7000;  // the scene ends when nobody touches the picture for this long
constexpr uint32_t MOVING_MS = 350;          // the finger counts as moving for this long after it last moved >= 3 px
constexpr uint32_t TRILL_INTERVAL_MS = 840;  // the stroking jingle comes at a steady beat while the finger moves

// ==== where things are in the game ======================================================================================
// The Plus Color ROM is mapped at 0xC00000; pictures are headers (w, h, palette count, flags, frames, 0xFF) followed by a
// big-endian RGB565 palette and 4-bit pixels.
constexpr uint32_t ROM_IMAGE_LO = 0x00C00000u, ROM_IMAGE_HI = 0x01000000u, ROM_IMAGE_MASK = 0x3FFFFFu;
constexpr uint32_t PET_IMAGE_LO = 0x00E00000u;  // the Tamagotchis' own pictures start here
// The pose table has one row of 32-bit image pointers per character, every row laid out the same: its poses from `poses` on (0 idle,
// 5 the "!" pose), and in its last three entries the 48x48 approach frame and the two 80x64 close-up faces. Visitors and shop
// characters have no close-up: zeros there. The two games have it in different places.
struct PetArt {
  uint32_t table;  // the first row
  int rowLength, rows, poses;
  uint32_t mark;    // the game's red "!" (16x16)
  uint32_t skull;   // the sign beside an ill Tamagotchi (16x16)
  uint32_t heart, note1, note2, sparkle;  // the small signs for the petting scene (16x16)
  uint32_t hunger;  // how full its Hunger meter is, 0 = empty (RAM)
};
constexpr PetArt PET_ART[] = {
    {0x00F6A5C0u, 41, 46, 11, 0x00E5E2D8u, 0x00E5EA14u, 0x00E5E6C0u, 0x00E5DED8u, 0x00E5DF6Cu, 0x00E5F00Cu, 0x00084125u},  // Plus Color
    {0x00F77DF8u, 47, 64, 17, 0x00E59D78u, 0x00E5A540u, 0x00E5A160u, 0x00E59978u, 0x00E59A0Cu, 0x00E5AAACu, 0x00084129u},  // Hexagontchi
};
constexpr int POSE_EXCLAMATION = 5;

// What it says at the screen: the first word of a message of the game's own (the chatter that starts "ねー♪", "Hey! ♪"), in an empty
// bubble of the game's own. Read from the ROM as it is, so a translated ROM says its own words in its own letters. (There is no
// "hello" in either game.)
struct Greeting {
  uint32_t table;    // the chatter's message pointers
  int message;       // which one
  uint32_t bubble;   // the empty 64x25 speech bubble
  uint32_t symbols;  // the small letters, 8x9: kana from `kana`, katakana, signs, digits, and (Hexagontchi) Latin
  uint32_t kana, katakana, digits, capitals, small;
  uint32_t pages;    // the English Plus Color has each page of a message as one picture: their addresses. 0: it has no such pages
};
constexpr uint32_t PLUS_COLOR_PAGES = 0x00C50800u;
constexpr Greeting GREETINGS[] = {
    {0x00C45760u, 28, 0x00E77590u, 0x00EA1214u, 0x00E9FB7Cu, 0x00EA06C8u, 0x00E9FA08u, 0, 0, PLUS_COLOR_PAGES},  // 14 Nov 2008
    {0x00C45308u, 28, 0x00E77590u, 0x00EA1214u, 0x00E9FB7Cu, 0x00EA06C8u, 0x00E9FA08u, 0, 0, PLUS_COLOR_PAGES},  // 22 Oct 2008
    {0x00C452C8u, 28, 0x00E77590u, 0x00EA1214u, 0x00E9FB7Cu, 0x00EA06C8u, 0x00E9FA08u, 0, 0, PLUS_COLOR_PAGES},  // 20 Oct 2008
    {0x00C5AB20u, 27, 0x00E7A530u, 0x00EA41BCu, 0x00EA2B24u, 0x00EA3670u, 0x00EA29B0u, 0x00EA51A0u, 0x00EA5554u, 0},  // Hexagontchi
};
constexpr int MARK_PALETTE_SLOT = 0x34;                                       // free in the room
constexpr int PICTURE_ROWS_Y0 = 28, PICTURE_ROWS_Y1 = 99;                     // the room band between the two icon rows
constexpr int OBJECT_SIZE = 16;

// Fields of one picture-list record.
enum : uint32_t {
  OBJ_IMAGE = 0,
  OBJ_X = 4,
  OBJ_Y = 6,
  OBJ_WIDTH = 8,
  OBJ_HEIGHT = 9,
  OBJ_PALETTE = 0xB,
  OBJ_FLAGS = 0xC,
  OBJ_FRAME = 0xE
};

// Scene geometry (game pixels).
constexpr int MIDDLE_X = 48, EXCLAMATION_Y = 50, MARK_X = 56, MARK_Y = 33;
constexpr int APPROACH_X = 40, APPROACH_Y = 48;
constexpr int CLOSEUP_X = 24, CLOSEUP_Y = 36;

// ==== state =============================================================================================================

static bool touchAwake = false;
static uint32_t touchReadyAt = 0;
static bool needLift = false;  // after a scene a finger that is still down is ignored until it lifts

static bool testTap = false, testLongPress = false;
static uint32_t testRubUntil = 0;

// ==== hearts ============================================================================================================

struct Heart {
  bool on;
  uint8_t beats;  // it has been there this long
  int16_t x, y;  // game pixels
  uint8_t sign;  // a heart, a note or a sparkle: SpriteId
};
constexpr int MAX_HEARTS = 6;
constexpr int HEART_BEATS = 3, HEART_RISE = 6;  // a beat's step up, in game pixels
static Heart hearts[MAX_HEARTS];
static bool heartsVisible = false;
static bool overlayVisible = false, overlayWasVisible = false;  // hearts or a speech bubble are on the picture

// The game's own small pictures, unpacked when a scene starts: the picture is painted from another task than the game runs in.
enum SpriteId : uint8_t { HEART, NOTE_1, NOTE_2, SPARKLE, SPRITES };
constexpr int SPRITE_W = 16, SPRITE_H = 16;
struct Sprite {
  uint8_t w, h;
  uint16_t pixels[SPRITE_H][SPRITE_W];  // 0: nothing there
};
static Sprite *sprites = nullptr;  // SPRITES of them (picturesReady)
static const PetArt *spritesOf = nullptr;

template <class Put>
static void drawSprite(SpriteId id, int x, int y, Put put) {
  const Sprite &sprite = sprites[id];
  for (int j = 0; j < sprite.h; j++) {
    for (int i = 0; i < sprite.w; i++) {
      if (sprite.pixels[j][i] && x + i >= 0 && x + i < LCD_PX / SCALE && y + j >= 0 && y + j < LCD_PX / SCALE)
        put(x + i, y + j, sprite.pixels[j][i]);
    }
  }
}

template <class Put>
static void drawSprites(Put put) {
  if (!sprites)
    return;
  for (const Heart &h : hearts) {
    if (h.on)
      drawSprite((SpriteId)h.sign, h.x, h.y, put);
  }
}

// The speech bubble, in game pixels: 0 nothing, else a colour of bubbleColours.
static volatile bool bigVisible = false;
constexpr int BUBBLE_W = 64, BUBBLE_H = 25, BUBBLE_X = 3, BUBBLE_Y = 28;
static uint8_t (*bubblePixels)[BUBBLE_W] = nullptr;  // BUBBLE_H rows (picturesReady)
static uint16_t bubbleColours[4];
static bool bubbleVisible = false;

static void showBubble(bool on) {
  bubbleVisible = on;
  overlayVisible = heartsVisible || bubbleVisible || bigVisible;
}

static void spawnHeart(int x, int y, SpriteId sign = HEART) {
  for (Heart &h : hearts) {
    if (h.on)
      continue;
    h = {true, 0, (int16_t)constrain(x, 0, LCD_PX / SCALE - SPRITE_W), (int16_t)max(y, 28), sign};
    heartsVisible = overlayVisible = true;
    return;
  }
}

static void clearHearts() {
  memset(hearts, 0, sizeof hearts);
  heartsVisible = false;
  showBubble(bubbleVisible);
}

// One beat: every heart takes a step straight up, and goes after HEART_BEATS.
static void stepHearts() {
  heartsVisible = false;
  for (Heart &h : hearts) {
    if (!h.on)
      continue;
    if (++h.beats >= HEART_BEATS) {
      h.on = false;
      continue;
    }
    h.y = (int16_t)(h.y - HEART_RISE);
    heartsVisible = true;
  }
  showBubble(bubbleVisible);
}

static void blendBubble(uint16_t *band, int bandTop) {
  for (int sy = 0; sy < BAND_DST; sy++) {
    const int above = bandTop + sy - LCD_Y0;
    const int row = above / SCALE - BUBBLE_Y;
    if (above < 0 || row < 0 || row >= BUBBLE_H)
      continue;
    for (int x = 0; x < BUBBLE_W; x++) {
      const uint8_t c = bubblePixels[row][x];
      if (!c)
        continue;
      for (int dx = 0; dx < SCALE; dx++)
        band[sy * LCD_PX + (BUBBLE_X + x) * SCALE + dx] = bubbleColours[c];
    }
  }
}

// A 32x32 pose of its own at twice its size, up at the glass (there is no hands-up picture of that size in the games).
constexpr int BIG = 2, POSE_SIZE = 32;
static uint16_t (*bigPose)[POSE_SIZE] = nullptr;  // POSE_SIZE rows (picturesReady)
static int bigX = 0, bigY = 0;

template <class Put>
static void drawBigPose(Put put) {
  for (int y = 0; y < POSE_SIZE * BIG; y++) {
    for (int x = 0; x < POSE_SIZE * BIG; x++) {
      const uint16_t colour = bigPose[y / BIG][x / BIG];
      if (colour && bigY + y >= 28 && bigY + y < 100)
        put(bigX + x, bigY + y, colour);
    }
  }
}

// Painted onto each band right before it is pushed to the panel.
static void blendOverlay(uint16_t *band, int bandTop) {
  if (bubbleVisible)
    blendBubble(band, bandTop);
  const auto put = [&](int x, int y, uint16_t colour) {
    for (int dy = 0; dy < SCALE; dy++) {
      const int sy = LCD_Y0 + y * SCALE + dy - bandTop;
      if (sy < 0 || sy >= BAND_DST)
        continue;
      for (int dx = 0; dx < SCALE; dx++)
        band[sy * LCD_PX + x * SCALE + dx] = colour;
    }
  };
  if (bigVisible)
    drawBigPose(put);
  drawSprites(put);
}

bool pettingNeedsFullRedraw() {
  const bool needed = overlayVisible || overlayWasVisible;
  overlayWasVisible = overlayVisible;
  return needed;
}

void pettingPaintOver(uint16_t *first, int across, int down, bool inverted, bool bgr) {
  const auto put = [=](int x, int y, uint16_t colour) {
    first[x * across + y * down] = lcdToPanelColour(colour, inverted, bgr);  // (there and back are the same)
  };
  if (bubbleVisible) {
    for (int y = 0; y < BUBBLE_H; y++) {
      for (int x = 0; x < BUBBLE_W; x++) {
        if (bubblePixels[y][x])
          put(BUBBLE_X + x, BUBBLE_Y + y, bubbleColours[bubblePixels[y][x]]);
      }
    }
  }
  if (bigVisible)
    drawBigPose(put);
  drawSprites(put);
}

// ==== sounds ============================================================================================================
// Pitches and lengths measured from video recordings of the real games.

// The "!" chirp: A5 D6 A6, the game's own notes, played exactly when the red "!" appears.
static const JingleNote TUNE_EXCLAMATION[] = {{880.3f, 61}, {1174.8f, 31}, {1760.6f, 61}};
// The two-note trill that goes with stroking.
static const JingleNote TUNE_STROKE[] = {{1475.0f, 45}, {1571.0f, 60}, {0, 60}, {1475.0f, 75}, {1571.0f, 50}};
// The game's win fanfare (the "+300 G" screen): a C major run, G6 E6 C6 E6 C7 G6 E6 C6 E6 G6 C7.
static const JingleNote TUNE_WIN[] = {{1568.0f, 55}, {0, 65},       {1318.5f, 50}, {0, 70},       {1046.5f, 60},
                                      {0, 70},       {1318.5f, 45}, {0, 70},       {2093.0f, 60}, {1568.0f, 50},
                                      {0, 20},       {1318.5f, 40}, {0, 15},       {1046.5f, 50}, {0, 20},
                                      {1318.5f, 38}, {0, 15},       {1568.0f, 55}, {0, 5},        {2093.0f, 125}};

// The game's own "no", as when a place to go is closed or an ill Tamagotchi is asked out (both games, from the core's tones 2026-12-20).
static const JingleNote TUNE_CANNOT[] = {{740.1f, 31}, {0, 92}, {523.2f, 123}};
// A step: the game's own short blip (E5). And its happy tune, as it comes up to the screen: the Tamagotchi Smart plays the same four
// notes there (both from the cores' tones, 2026-12-20). It plays it again each time it gets happier.
static const JingleNote TUNE_STEP[] = {{659.3f, 23}};
static const JingleNote TUNE_HAPPY[] = {{1318.6f, 31}, {1396.6f, 31}, {0, 61}, {1662.2f, 31}, {1760.6f, 61}};

template <size_t N>
static void playTune(const char *name, const JingleNote (&notes)[N]) {
  Serial.printf("[pet] tune %s\n", name);
  audioPlayJingle(notes, (int)N, true);
}

void pettingTune(int tune) {
  switch (tune) {
    case 1: playTune("exclamation", TUNE_EXCLAMATION); break;
    case 2: playTune("step", TUNE_STEP); break;
    case 3: playTune("stroke", TUNE_STROKE); break;
    case 4: playTune("happier", TUNE_HAPPY); break;
    case 5: playTune("win", TUNE_WIN); break;
    case 6: playTune("cannot", TUNE_CANNOT); break;
    case 7: playTune("happy", TUNE_HAPPY); break;
  }
}

// ==== the game's picture list ===========================================================================================
// The picture list is a table of 16-byte records in the game's RAM. The pet is the 32x32 record whose image is in the
// Tamagotchis' picture area. Scenes edit that record (image, position, size) and have the game's renderer redraw the room.

static uint32_t paletteHigh = 0, paletteLow = 0;  // the game's colour tables (high / low byte of each RGB565 entry)
static int paletteBase = 0;                       // the pet's first palette slot
static uint32_t paletteLoadedFor = 0;             // the image whose palette is in the tables now

// In its room the Tamagotchi's record stands between two groups that are always there, in both games: the eight places for droppings
// before it, and six empty records for the signs beside it after it, always spaced like this (the group stands left or right of the
// Tamagotchi). In the Hexagontchi what it wears comes in between, at its own place. No other screen has both: not the garden, the menus,
// kitchen, bath, shops, games or park, nor the bed (every one of those looked at on the PC, 2026-12-19).
constexpr int DROPPING_X[] = {112, 96}, DROPPING_Y[] = {80, 64, 48, 32}, DROPPINGS = 8;
constexpr int SIGN_DX[] = {0, 10, 19, 28, 37, 46}, SIGN_Y[] = {55, 60, 60, 60, 60, 60}, SIGNS = 6, MAX_WORN = 4;

static bool droppingPlacesAt(uint32_t r) {
  for (int i = 0; i < DROPPINGS; i++, r += OBJECT_SIZE) {
    if ((int16_t)mem_read16(E, r + OBJ_X) != DROPPING_X[i / 4] || (int16_t)mem_read16(E, r + OBJ_Y) != DROPPING_Y[i % 4])
      return false;
  }
  return true;
}

static bool signsAt(uint32_t r) {
  const int x0 = (int16_t)mem_read16(E, r + OBJ_X);
  for (int i = 0; i < SIGNS; i++, r += OBJECT_SIZE) {
    if (mem_read32(E, r + OBJ_IMAGE) != 0 || (int16_t)mem_read16(E, r + OBJ_X) != x0 + SIGN_DX[i] ||
        (int16_t)mem_read16(E, r + OBJ_Y) != SIGN_Y[i])
      return false;
  }
  return true;
}

static bool isCharacter(uint32_t r) {
  const uint32_t image = mem_read32(E, r + OBJ_IMAGE);
  return image >= PET_IMAGE_LO && image < ROM_IMAGE_HI && mem_read8(E, r + OBJ_WIDTH) == 32 && mem_read8(E, r + OBJ_HEIGHT) == 32;
}

// The game's picture list now: false while there is none.
static bool pictureList(uint32_t *first, uint32_t *end) {
  uint32_t countAddress = 0, table = 0;
  hlepc_get_cfg(&countAddress, &table);
  if (!table) {
    if (!hlepc_find(E))
      return false;
    hlepc_get_cfg(&countAddress, &table);
  }
  const int count = mem_read8(E, countAddress);
  if (count < 6 || count > 40)
    return false;
  *first = table;
  *end = table + (uint32_t)count * OBJECT_SIZE;
  return true;
}

// Its room, the garden or its bed: the signs' records are in the list. Not the menus, shops and games.
static bool atHome() {
  uint32_t first, end;
  if (!pictureList(&first, &end))
    return false;
  for (uint32_t r = first; r + SIGNS * OBJECT_SIZE <= end; r += OBJECT_SIZE) {
    if (signsAt(r))
      return true;
  }
  return false;
}

// The Tamagotchi's record, and how many records of what it wears follow it. False unless it is in its room and awake.
static bool findPetRecord(uint32_t *record, int *worn) {
  uint32_t table, end;
  if (!pictureList(&table, &end))
    return false;
  uint32_t found = table;
  while (found < end && !isCharacter(found))
    found += OBJECT_SIZE;
  if (found < table + DROPPINGS * OBJECT_SIZE || !droppingPlacesAt(found - DROPPINGS * OBJECT_SIZE))
    return false;
  for (int n = 0; n <= MAX_WORN; n++) {
    const uint32_t next = found + (uint32_t)(n + 1) * OBJECT_SIZE;
    if (next + SIGNS * OBJECT_SIZE > end)
      return false;
    if (signsAt(next)) {
      for (uint32_t r = next + SIGNS * OBJECT_SIZE; r < end; r += OBJECT_SIZE) {
        if (isCharacter(r))  // it has company
          return false;
      }
      *record = found;
      *worn = n;
      return true;
    }
    if (mem_read16(E, next + OBJ_X) != mem_read16(E, found + OBJ_X) || mem_read16(E, next + OBJ_Y) != mem_read16(E, found + OBJ_Y))
      return false;
  }
  return false;
}

static bool imageInfo(uint32_t image, int *w, int *h, int *paletteCount) {
  if (image < ROM_IMAGE_LO || image >= ROM_IMAGE_HI)
    return false;
  const uint8_t *q = rom_ptr(E, image & ROM_IMAGE_MASK);
  if (q[5] != 0xFF || q[0] < 8 || q[0] > 128 || q[1] < 8 || q[1] > 128 || q[2] < 2 || q[2] > 16)
    return false;
  *w = q[0];
  *h = q[1];
  *paletteCount = q[2];
  return true;
}

static bool imageIs(uint32_t image, int width, int height) {
  int w, h, pc;
  return imageInfo(image, &w, &h, &pc) && w == width && h == height;
}

// ---- what it says ----

static int imagePixel(uint32_t image, int frame, int x, int y) {
  const int w = mem_read8(E, image), h = mem_read8(E, image + 1), colours = mem_read8(E, image + 2), p = y * w + x;
  const uint8_t two = mem_read8(E, image + 6 + 2 * colours + (uint32_t)(frame * ((w * h + 1) / 2) + p / 2));
  return (p & 1) ? two >> 4 : two & 15;
}

constexpr int INK = 2;  // the colour of the letters, and the bubble's outline
constexpr int WORD_W = 46, WORD_H = 12;
static uint8_t (*greetingPixels)[WORD_W] = nullptr;  // the greeting's pixels, WORD_H rows (picturesReady)

// The letters of the message, up to its note sign. The width, 0 if there is none.
static int wordFromLetters(const Greeting &g, uint32_t text) {
  constexpr uint8_t LINE_END = 0xFF, SPACE = 0x6C, NOTE = 0x65;
  int x = 0;
  for (int i = 0; i < 10; i++) {
    const int c = mem_read8(E, text + (uint32_t)i);
    if (c == 0 || c == LINE_END)
      break;
    uint32_t atlas = 0;
    int first = 0;
    if (c <= 0x50)
      atlas = g.kana, first = 1;
    else if (c <= 0x6C)
      atlas = g.symbols, first = 0x51;
    else if (c <= 0x76)
      atlas = g.digits, first = 0x6D;
    else if (c <= 0xC6)
      atlas = g.katakana, first = 0x77;
    else if (c <= 0xE0)
      atlas = g.capitals, first = 0xC7;
    else
      atlas = g.small, first = 0xE1;
    if (c == SPACE) {
      x += 2;
      continue;
    }
    if (!atlas || !imageIs(atlas, 8, 9))
      return 0;
    int left = 8, right = -1;  // the letters of the atlas stand in cells of 8: one pixel between them here
    for (int px = 0; px < 8; px++) {
      for (int y = 0; y < 9; y++) {
        if (imagePixel(atlas, c - first, px, y) == INK) {
          left = min(left, px);
          right = px;
        }
      }
    }
    if (right >= 0) {
      if (x + right - left + 1 > WORD_W)
        break;
      for (int y = 0; y < 9; y++) {
        for (int px = left; px <= right; px++)
          greetingPixels[y][x + px - left] = imagePixel(atlas, c - first, px, y) == INK;
      }
      x += right - left + 2;
    }
    if (c == NOTE)
      break;
  }
  return x ? x - 1 : 0;
}

// The same from a page that is one picture: the first line as far as the second gap between words ("Hey!", the note).
static int wordFromPage(uint32_t page) {
  if (!imageIs(page, 110, 24))
    return 0;
  int blank = 0, gaps = 0, start = -1, end = 0, firstEnd = 0;
  for (int x = 0; x < 110 && gaps < 2; x++) {
    bool ink = false;
    for (int y = 0; y < WORD_H; y++)
      ink |= imagePixel(page, 0, x, y) == INK;
    if (ink) {
      if (start < 0)
        start = x;
      end = x + 1;
      blank = 0;
    } else if (start >= 0 && ++blank == 3) {
      if (++gaps == 1)
        firstEnd = end;
    }
  }
  if (start < 0)
    return 0;
  if (end - start > WORD_W)
    end = firstEnd ? firstEnd : start + WORD_W;
  const int width = min(end - start, WORD_W);
  for (int y = 0; y < WORD_H; y++) {
    for (int x = 0; x < width; x++)
      greetingPixels[y][x] = imagePixel(page, 0, start + x, y) == INK;
  }
  return width;
}

static uint16_t imageColour(uint32_t image, int n) {  // (the ROM has red and blue the other way round)
  const uint16_t v = (uint16_t)(mem_read8(E, image + 6 + 2 * n) << 8 | mem_read8(E, image + 7 + 2 * n));
  return (uint16_t)(v << 11 | (v & 0x07E0) | v >> 11);
}

// Room for the unpacked pictures, 6 KB: in PSRAM, from the first visit on. As plain variables they were inside the chip for good, in every
// game, and with the radio of the board link on only 10 KB were left there (COM6, 25 December).
static bool picturesReady() {
  if (sprites)
    return true;
  constexpr size_t SPRITES_BYTES = SPRITES * sizeof(Sprite), POSE_BYTES = POSE_SIZE * sizeof *bigPose;
  uint8_t *room = (uint8_t *)heap_caps_calloc(1, SPRITES_BYTES + POSE_BYTES + BUBBLE_H * BUBBLE_W + WORD_H * WORD_W, MALLOC_CAP_SPIRAM);
  if (!room)
    return false;
  bigPose = (uint16_t (*)[POSE_SIZE])(room + SPRITES_BYTES);
  bubblePixels = (uint8_t (*)[BUBBLE_W])(room + SPRITES_BYTES + POSE_BYTES);
  greetingPixels = (uint8_t (*)[WORD_W])(room + SPRITES_BYTES + POSE_BYTES + BUBBLE_H * BUBBLE_W);
  sprites = (Sprite *)room;
  return true;
}

static void loadSprites(const PetArt &art) {
  if (spritesOf == &art)
    return;
  const uint32_t images[SPRITES] = {art.heart, art.note1, art.note2, art.sparkle};
  for (int n = 0; n < SPRITES; n++) {
    Sprite &sprite = sprites[n];
    memset(&sprite, 0, sizeof sprite);
    int w, h, colours;
    if (!images[n] || !imageInfo(images[n], &w, &h, &colours) || w > SPRITE_W || h > SPRITE_H)
      continue;
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) {
        const int c = imagePixel(images[n], 0, x, y);
        sprite.pixels[y][x] = c ? (imageColour(images[n], c) ? imageColour(images[n], c) : 1) : 0;
      }
    }
    sprite.w = (uint8_t)w;
    sprite.h = (uint8_t)h;
  }
  spritesOf = &art;
}

static bool isRom(uint32_t address) {
  return address >= ROM_IMAGE_LO && address < ROM_IMAGE_HI;
}

// Draws the bubble for this ROM into bubblePixels. False: this ROM's greeting was not found, and it says nothing.
static bool makeBubble() {
  constexpr uint8_t PAGE_CODE = 0xC7;  // in the English Plus Color: the first code that stands for a page
  constexpr int PAGE_CODES = 56, PAGE_PLACES = 24;
  constexpr int CUT_AT = 12, CUT_MAX = 26, TEXT_X = 9, TEXT_ROOM = 46, TEXT_MIDDLE_Y = 8;  // of the empty bubble; these columns are alike
  for (const Greeting &g : GREETINGS) {
    if (!imageIs(g.bubble, BUBBLE_W, BUBBLE_H))
      continue;
    const uint32_t text = mem_read32(E, g.table + (uint32_t)g.message * 4);
    if (!isRom(text) || !isRom(mem_read32(E, g.table)) || !isRom(mem_read32(E, g.table + 79 * 4)))
      continue;
    memset(greetingPixels, 0, WORD_H * sizeof *greetingPixels);
    int width = 0;
    bool page = false;
    if (g.pages) {
      for (int place = 0; place < PAGE_PLACES && !page; place++) {
        const int c = mem_read8(E, text + (uint32_t)place);
        if (c == 0)
          break;
        if (c >= PAGE_CODE) {
          page = true;
          const uint32_t image = mem_read32(E, g.pages + (uint32_t)(place * PAGE_CODES + c - PAGE_CODE) * 4);
          width = isRom(image) ? wordFromPage(image) : 0;
        }
      }
    }
    if (!page)
      width = wordFromLetters(g, text);
    if (!width)
      continue;
    int top = WORD_H, bottom = -1;
    for (int y = 0; y < WORD_H; y++) {
      for (int x = 0; x < width; x++) {
        if (greetingPixels[y][x]) {
          top = min(top, y);
          bottom = y;
        }
      }
    }
    if (bottom < 0)
      continue;
    const int cut = constrain(TEXT_ROOM - width - 4, 0, CUT_MAX);  // the bubble is made as wide as the word needs
    for (int y = 0; y < BUBBLE_H; y++) {
      for (int x = 0; x < BUBBLE_W; x++) {
        const int from = x < CUT_AT ? x : x + cut;
        bubblePixels[y][x] = from < BUBBLE_W ? (imagePixel(g.bubble, 0, from, y) & 3) : 0;
      }
    }
    for (int c = 1; c < 4; c++)
      bubbleColours[c] = imageColour(g.bubble, c);
    const int x0 = TEXT_X + (TEXT_ROOM - cut - width) / 2, y0 = TEXT_MIDDLE_Y - (bottom - top) / 2;
    for (int y = top; y <= bottom; y++) {
      for (int x = 0; x < width; x++) {
        if (greetingPixels[y][x])
          bubblePixels[y0 + y - top][x0 + x] = INK;
      }
    }
    return true;
  }
  return false;
}

static bool closeUpAt(uint32_t lastThree) {
  return imageIs(mem_read32(E, lastThree), 48, 48) && imageIs(mem_read32(E, lastThree + 4), 80, 64) &&
         imageIs(mem_read32(E, lastThree + 8), 80, 64);
}

// Which of the two games this is: the one whose first row ends in a close-up. NULL: neither (no petting scene then).
static const PetArt *petArt() {
  for (const PetArt &art : PET_ART) {
    if (closeUpAt(art.table + (uint32_t)(art.rowLength - 3) * 4))
      return &art;
  }
  return nullptr;
}

// Ill (the skull is beside it) or with nothing left on its Hunger meter: it needs looking after first.
static bool needsCare() {
  const PetArt *art = petArt();
  uint32_t first, end;
  if (!art || !pictureList(&first, &end))
    return false;
  if (mem_read8(E, art->hunger) == 0)
    return true;
  for (uint32_t r = first; r < end; r += OBJECT_SIZE) {
    if (mem_read32(E, r + OBJ_IMAGE) == art->skull)
      return true;
  }
  return false;
}

// The frames of the character this pose belongs to; *approach is 0 for a character without a close-up. False when the pose is not
// in the table.
static uint32_t characterPoses = 0;  // its poses in the table, set by findCloseUpFrames

static bool findCloseUpFrames(const PetArt &art, uint32_t pose, uint32_t *exclamation, uint32_t *approach, uint32_t *faceA,
                              uint32_t *faceB) {
  const int entries = art.rowLength * art.rows;
  for (int i = 0; i < entries; i++) {
    if (mem_read32(E, art.table + (uint32_t)i * 4) != pose)
      continue;
    const uint32_t row = art.table + (uint32_t)(i / art.rowLength * art.rowLength) * 4;
    const uint32_t lastThree = row + (uint32_t)(art.rowLength - 3) * 4;
    characterPoses = row + (uint32_t)art.poses * 4;
    *exclamation = mem_read32(E, characterPoses + POSE_EXCLAMATION * 4);
    if (!imageIs(*exclamation, 32, 32))
      *exclamation = pose;
    *approach = closeUpAt(lastThree) ? mem_read32(E, lastThree) : 0;
    *faceA = mem_read32(E, lastThree + 4);
    *faceB = mem_read32(E, lastThree + 8);
    return true;
  }
  return false;
}

// Every image has its own colour order: put its palette into the game's colour tables at the pet's slot.
static void loadPalette(uint32_t image) {
  if (image == paletteLoadedFor)
    return;
  int w, h, pc;
  if (!imageInfo(image, &w, &h, &pc))
    return;
  const uint8_t *q = rom_ptr(E, image & ROM_IMAGE_MASK);
  for (int n = 1; n < pc && n < 16; n++) {
    const uint32_t slot = (uint32_t)(paletteBase + n) & 0xFF;
    mem_write8(E, paletteHigh + slot, q[6 + 2 * n]);
    mem_write8(E, paletteLow + slot, q[7 + 2 * n]);
  }
  paletteLoadedFor = image;
}

// Points the pet's record at an image (palette offset stays).
static void setPetImage(uint32_t record, uint32_t image, int x, int y) {
  int w, h, pc;
  if (!imageInfo(image, &w, &h, &pc))
    return;
  loadPalette(image);
  mem_write16(E, record + OBJ_IMAGE, (uint16_t)(image & 0xFFFF));
  mem_write16(E, record + OBJ_IMAGE + 2, (uint16_t)(image >> 16));
  mem_write16(E, record + OBJ_X, (uint16_t)(int16_t)x);
  mem_write16(E, record + OBJ_Y, (uint16_t)(int16_t)y);
  mem_write8(E, record + OBJ_WIDTH, (uint8_t)w);
  mem_write8(E, record + OBJ_HEIGHT, (uint8_t)h);
  mem_write8(E, record + OBJ_FLAGS, 0);
  mem_write16(E, record + OBJ_FRAME, (uint16_t)(2 * pc));
}

// The game's red "!" is appended to the picture list as an extra record while it is shown.
static uint32_t markRecord = 0, markCountAddress = 0;
static int markOldCount = 0;
static uint8_t markPaletteSaved[12], markRecordSaved[OBJECT_SIZE];  // (what was there before, put back by hideMark)
constexpr int MARK_PALETTE_ENTRIES = 6;

static void showMark(uint32_t markImage, int x, int y) {
  int w, h, pc;
  if (!imageInfo(markImage, &w, &h, &pc) || w != 16 || h != 16)
    return;
  uint32_t countAddress = 0, table = 0;
  hlepc_get_cfg(&countAddress, &table);
  const int count = mem_read8(E, countAddress);
  if (count < 6 || count > 30)
    return;
  const uint32_t record = table + (uint32_t)count * OBJECT_SIZE;
  if (!markRecord) {
    markOldCount = count;
    markCountAddress = countAddress;
    const uint8_t *q = rom_ptr(E, markImage & ROM_IMAGE_MASK);
    for (int i = 0; i < MARK_PALETTE_ENTRIES; i++) {
      const uint32_t slot = (uint32_t)(MARK_PALETTE_SLOT + i);
      markPaletteSaved[2 * i] = mem_read8(E, paletteHigh + slot);
      markPaletteSaved[2 * i + 1] = mem_read8(E, paletteLow + slot);
    }
    for (int i = 1; i < pc && i < MARK_PALETTE_ENTRIES; i++) {
      const uint32_t slot = (uint32_t)(MARK_PALETTE_SLOT + i);
      mem_write8(E, paletteHigh + slot, q[6 + 2 * i]);
      mem_write8(E, paletteLow + slot, q[7 + 2 * i]);
    }
    for (int i = 0; i < OBJECT_SIZE; i++) {
      markRecordSaved[i] = mem_read8(E, record + i);
      mem_write8(E, record + i, 0);
    }
    mem_write16(E, record + OBJ_IMAGE, (uint16_t)(markImage & 0xFFFF));
    mem_write16(E, record + OBJ_IMAGE + 2, (uint16_t)(markImage >> 16));
    mem_write8(E, record + OBJ_WIDTH, 16);
    mem_write8(E, record + OBJ_HEIGHT, 16);
    mem_write8(E, record + OBJ_PALETTE, MARK_PALETTE_SLOT);
    mem_write16(E, record + OBJ_FRAME, (uint16_t)(2 * pc));
    mem_write8(E, countAddress, (uint8_t)(count + 1));
    markRecord = record;
  }
  mem_write16(E, markRecord + OBJ_X, (uint16_t)(int16_t)x);
  mem_write16(E, markRecord + OBJ_Y, (uint16_t)(int16_t)y);
}

static void hideMark() {
  if (!markRecord)
    return;
  mem_write8(E, markCountAddress, (uint8_t)markOldCount);
  for (int i = 0; i < OBJECT_SIZE; i++)
    mem_write8(E, markRecord + i, markRecordSaved[i]);
  for (int i = 0; i < MARK_PALETTE_ENTRIES; i++) {
    const uint32_t slot = (uint32_t)(MARK_PALETTE_SLOT + i);
    mem_write8(E, paletteHigh + slot, markPaletteSaved[2 * i]);
    mem_write8(E, paletteLow + slot, markPaletteSaved[2 * i + 1]);
  }
  markRecord = 0;
}

// Redraws the room with the game's own routine.
static void paintRoom() {
  hlepc_repaint(E, PICTURE_ROWS_Y0, PICTURE_ROWS_Y1, 0, PANEL_W - 1);
  renderLcd(true);
}

// ==== test hooks and touch input ======================================================================================

void pettingTestTap() {
  testTap = true;
}
void pettingTestLongPress() {
  testLongPress = true;
}
void pettingTestRub(uint32_t ms) {
  testRubUntil = millis() + ms;
  Serial.printf("[pet] synthetic rub for %u s\n", (unsigned)(ms / 1000));
}

// A finger position: the real touch chip, or a synthetic left-right rub for testing without fingers.
static bool readFinger(int *x, int *y) {
  const uint32_t ms = millis();
  if (ms < testRubUntil) {
    *x = 240 + (int)(85 * sinf(ms * 0.012f));
    *y = 250;
    return true;
  }
  return displayGameTouch(x, y);
}

void pettingCapturePanel() {
  static uint16_t *shot = nullptr;
  if (!shot)
    shot = (uint16_t *)heap_caps_malloc((size_t)LCD_PX * LCD_PX * 2, MALLOC_CAP_SPIRAM);
  if (!shot)
    return;
  displayCaptureStart(shot);
  const uint32_t t0 = millis();
  while (!displayCaptureDone() && millis() - t0 < 600) {
    renderLcd(true);
    delay(5);
  }
  displayCaptureStop();
  char header[40];
  const int headerLength = snprintf(header, sizeof header, "[shot] %d %d#", LCD_PX, LCD_PX);
  Serial.write((const uint8_t *)header, headerLength);
  boardSerialSend((const uint8_t *)shot, (size_t)LCD_PX * LCD_PX * 2);
}

// Serial commands that still work while a scene has the game paused.
static void serviceTestCommands() {
  while (Serial.available()) {
    const int ch = Serial.read();
    if (ch == ';')
      pettingTestRub(6000);
    else if (ch == '$')
      pettingCapturePanel();
  }
}

static bool cancelled = false;  // C was pressed: the scene ends at once
static uint8_t keysBefore = 0;

// The keys pressed since the last look.
static uint8_t newKeys() {
  const uint8_t keys = buttonsRead();
  const uint8_t pressed = keys & (uint8_t)~keysBefore;
  keysBefore = keys;
  if (pressed & KEY_C)
    cancelled = true;
  return pressed;
}

// The Replay mod while a scene has the game paused: its finger, its card, and the picture as often as the game's loop draws it. Its GIF's time
// passes with the pictures it is given, also when they are the same, and its flash is painted with them.
static void keepRecording() {
  constexpr uint32_t PICTURE_EVERY_MS = 33;
  static uint32_t lastMs = 0;
  const uint32_t ms = millis();
  replayStep(ms);
  if (!boardReplayRecording() || ms - lastMs < PICTURE_EVERY_MS)
    return;
  lastMs = ms;
  renderLcd(false);
}

// Waits while still answering the serial test commands.
static void waitAnswering(uint32_t ms) {
  const uint32_t t0 = millis();
  while (!cancelled && millis() - t0 < ms) {
    newKeys();
    serviceTestCommands();
    keepRecording();
    delay(5);
  }
}

// Detects direction reversals of a finger moving left and right.
struct StrokeTracker {
  bool down = false;
  int extreme = 0;  // the furthest the finger got in the current direction
  int direction = 0;
  uint32_t reversalAt[4] = {0, 0, 0, 0};
  int reversals = 0;
  uint32_t lastReversal = 0;

  void lift() {
    down = false;
    direction = 0;
    reversals = 0;
  }
  // The finger is at x. True when this sample reversed the direction (one stroke).
  bool update(int x, uint32_t ms) {
    if (!down) {
      down = true;
      extreme = x;
      direction = 0;
      return false;
    }
    if (direction == 0) {
      if (abs(x - extreme) >= STROKE_PX) {
        direction = x > extreme ? 1 : -1;
        extreme = x;
      }
      return false;
    }
    const bool reversed = direction > 0 ? (x <= extreme - STROKE_PX) : (x >= extreme + STROKE_PX);
    if (reversed) {
      direction = -direction;
      extreme = x;
      reversalAt[reversals++ & 3] = ms;
      lastReversal = ms;
      return true;
    }
    if (direction > 0 ? x > extreme : x < extreme)
      extreme = x;
    return false;
  }
  int recentReversals(uint32_t ms, uint32_t window) const {
    int n = 0;
    for (int k = 0; k < 4 && k < reversals; k++) {
      if (ms - reversalAt[k] < window)
        n++;
    }
    return n;
  }
};

static bool insidePicture(int x, int y) {
  return x >= LCD_X0 && x < LCD_X0 + LCD_PX && y >= LCD_Y0 && y < LCD_Y0 + LCD_PX;
}

// ==== happiness =========================================================================================================
// Being stroked makes it happier, as much as a snack (without the weight): every STROKES_PER_HAPPY strokes in the room, and every time it
// is stroked enough up at the glass. The game's own routine does it (r6 = how much): it stops at what this Tamagotchi's Happy bar holds, which grows with its
// training, starts the timer it falls by again and ends a call for attention. The Hexagontchi has Smarts in its place: left alone.
constexpr int STROKES_PER_HAPPY = 10;
constexpr uint32_t ADD_HAPPY_PC = 0x00C3BA22u, ADD_HAPPY_BYTES = 134, ADD_HAPPY_HASH = 0x5F05AA1Fu;
constexpr uint32_t HAPPY_ADDRESS = 0x0008412Cu;
static int happyStrokes = 0;

static void makeHappier() {
  if (!E->dev.debug_strap_high)
    return;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < ADD_HAPPY_BYTES; i++)
    hash = (hash ^ mem_read8(E, ADD_HAPPY_PC + i)) * 16777619u;
  if (hash != ADD_HAPPY_HASH) {
    Serial.println("[pet] another version of the game: its happiness is left alone");
    return;
  }
  const int before = mem_read8(E, HAPPY_ADDRESS);
  const int ok = cpu_call(E, ADD_HAPPY_PC, 1);
  Serial.printf("[pet] happy %d -> %d%s\n", before, mem_read8(E, HAPPY_ADDRESS), ok ? "" : " (the game's routine did not come back)");
}

static void countStroke() {
  if (++happyStrokes < STROKES_PER_HAPPY)
    return;
  happyStrokes = 0;
  makeHappier();
}

// ==== the scene =========================================================================================================

namespace scene {

static uint32_t record;        // the pet's picture-list record
static uint32_t faceA, faceB;  // the close-up's calm and happy faces

// ---- on its way to the screen ----
// Whole pictures, a beat each: it stands in the middle of the room, then runs up to the glass in the game's own picture for that, on one
// foot and, mirrored, on the other.
constexpr uint8_t FLAG_MIRRORED = 0x10;
enum Pose : uint8_t { IDLE = 0, IDLE_2 = 1, JOY = 5, BACK = 12, SKIP = 18 };
// How it comes, another way each time (the owner's pick of six, 22 December): as above; the same with a hop at the glass, its hands up, before
// it speaks; skipping where it stands first; popping up from below the picture; or straight over without standing there.
enum Arrival : uint8_t { WALKS, HANDS_UP, SKIPS, POPS_UP, STRAIGHT_OVER, ARRIVALS };
static uint8_t arrival = ARRIVALS;  // the last one (ARRIVALS: none yet)

// One of `n` at random, any but the last one (`last` = n: there was none).
static uint8_t another(uint8_t last, int n) {
  return (uint8_t)(last >= n ? esp_random() % n : (last + 1 + esp_random() % (n - 1)) % n);
}

static int roomY;  // where it stands in the room

static void showCloseUp(uint32_t face, int dx, int dy) {
  bigVisible = false;
  showBubble(bubbleVisible);
  setPetImage(record, face, CLOSEUP_X + dx, CLOSEUP_Y + dy);
  paintRoom();  // (the hearts are painted with it)
}

// The empty rows under a 32x32 pose. The hands-up pose is drawn with its feet in the air: it would hover when it should be standing.
static int emptyRowsBelow(uint32_t image) {
  for (int y = POSE_SIZE - 1; y >= 0; y--) {
    for (int x = 0; x < POSE_SIZE; x++) {
      if (imagePixel(image, 0, x, y))
        return POSE_SIZE - 1 - y;
    }
  }
  return 0;
}

// Its feet are `lift` above the bottom of the picture.
static void loadBig(Pose pose, int lift, bool mirrored = false) {
  uint32_t image = mem_read32(E, characterPoses + pose * 4);
  if (!imageIs(image, POSE_SIZE, POSE_SIZE))
    image = mem_read32(E, characterPoses);
  for (int y = 0; y < POSE_SIZE; y++) {
    for (int x = 0; x < POSE_SIZE; x++) {
      const int c = imagePixel(image, 0, x, y);
      bigPose[y][mirrored ? POSE_SIZE - 1 - x : x] = c ? (imageColour(image, c) ? imageColour(image, c) : 1) : 0;
    }
  }
  bigX = MIDDLE_X + POSE_SIZE / 2 - POSE_SIZE * BIG / 2;
  bigY = 100 - POSE_SIZE * BIG + emptyRowsBelow(image) * BIG - lift;
}

static void showBig() {
  bigVisible = true;
  showBubble(bubbleVisible);
  mem_write16(E, record + OBJ_Y, 128);  // the record itself is out of the picture meanwhile
  paintRoom();
}

// ---- what it does each time it gets happier ----
// Exactly with the beep, in beats of the game's: a bounce with a heart, a sparkle or a note on either side of its
// head. The last time it does its big finish instead, with the win fanfare.
constexpr int REACTION_BEATS = 3, DUCK = 5, JUMP_HEIGHT = 8, LEAN = 5;

// Beside the picture that is up now: past its widest place as far down as the hearts reach.
static void popHearts(bool last, SpriteId leftSign = HEART, SpriteId rightSign = HEART, int howMany = 2) {
  clearHearts();
  constexpr int DOWN = 6, REACH = DOWN + SPRITE_H;
  const int width = last ? POSE_SIZE * BIG : 80, height = 64;
  int left = width, right = 0, top = -1;
  for (int y = 0; y < height && (top < 0 || y < top + REACH); y++) {
    for (int x = 0; x < width; x++) {
      if (last ? bigPose[y / BIG][x / BIG] != 0 : imagePixel(faceB, 0, x, y) != 0) {
        if (top < 0)
          top = y;
        left = min(left, x);
        right = max(right, x);
      }
    }
  }
  const int x0 = last ? bigX : CLOSEUP_X, y0 = (last ? bigY : CLOSEUP_Y) + top + DOWN;
  spawnHeart(x0 + left - 15, y0, leftSign);
  spawnHeart(x0 + right, y0, rightSign);
  if (howMany > 2) {
    spawnHeart(x0 + (left + right) / 2 - 7, y0 - 14, leftSign);
    spawnHeart(x0 + left - 15, y0 + 22, leftSign);
    spawnHeart(x0 + right, y0 + 22, rightSign);
  }
}

// Two hearts, two sparkles or two notes: any but the last ones.
static void popReward() {
  static constexpr SpriteId PAIRS[][2] = {{HEART, HEART}, {SPARKLE, SPARKLE}, {NOTE_1, NOTE_2}};
  static uint8_t which = 3;  // the last pair (3: none yet)
  which = another(which, 3);
  Serial.printf("[pet] reward sign %d\n", which);
  popHearts(false, PAIRS[which][0], PAIRS[which][1]);
}

static void showReaction(int beat) {
  const bool high = !(beat & 1);  // up on the beep, down, up
  showCloseUp(high ? faceB : faceA, 0, high ? 0 : DUCK);
}

// The big finish, a beat each: whole pictures at the game's own speed (faster looked hurried, and more pictures too smooth). Low hops: a high
// one looks like floating. Another one each time, the owner's pick (22 December).
struct FinishBeat {
  Pose pose;
  bool mirrored;
  uint8_t hop;
  uint8_t howMany;  // signs that come up with it: 0, 2 or 5
  SpriteId left, right;
};
constexpr int FINISH_BEATS = 6, FINISHES = 4, MANY_HEARTS = 3;
constexpr FinishBeat FINISH[FINISHES][FINISH_BEATS] = {
    // two hops, its hands up
    {{JOY, false, JUMP_HEIGHT, 2, HEART, HEART}, {IDLE}, {JOY, false, JUMP_HEIGHT, 2, HEART, HEART}, {IDLE}, {JOY}, {JOY}},
    // a hop with notes, one with sparkles
    {{JOY, false, JUMP_HEIGHT, 2, NOTE_1, NOTE_2}, {IDLE}, {JOY, false, JUMP_HEIGHT, 2, SPARKLE, SPARKLE}, {IDLE}, {JOY, false, 0, 2, HEART, HEART}, {JOY}},
    // skips to one side and the other
    {{SKIP, false, 4, 2, NOTE_1, NOTE_2}, {SKIP, true}, {SKIP, false, 4, 2, NOTE_1, NOTE_2}, {SKIP, true}, {JOY, false, 0, 2, HEART, HEART}, {JOY}},
    // five hearts at once: one more happiness
    {{JOY, false, JUMP_HEIGHT, 5, HEART, HEART}, {IDLE}, {JOY, false, JUMP_HEIGHT}, {IDLE}, {JOY}, {JOY}},
};

static void bigFinish() {
  static uint8_t finish = FINISHES;  // the last one (FINISHES: none yet)
  finish = another(finish, FINISHES);
  Serial.printf("[pet] finish %d\n", finish);
  if (finish == MANY_HEARTS)
    makeHappier();
  for (int n = 0; n < FINISH_BEATS && !cancelled; n++) {
    const FinishBeat &beat = FINISH[finish][n];
    stepHearts();
    loadBig(beat.pose, 0, beat.mirrored);
    if (beat.hop) {
      int head = 0;  // the rows above it: it jumps no higher than the top of the room
      for (bool found = false; !found && head < POSE_SIZE; head += !found) {
        for (int x = 0; x < POSE_SIZE; x++)
          found |= bigPose[head][x] != 0;
      }
      bigY -= constrain(bigY + head * BIG - 28, 4, beat.hop);
    }
    if (beat.howMany)
      popHearts(true, beat.left, beat.right, beat.howMany);
    showBig();
    waitAnswering(BEAT_MS);
  }
  clearHearts();
}

// It stays until it has had enough, or is not stroked any more. While it is stroked it keeps its calm face and leans to the side the
// finger is on; not stroked, it breathes. Each time it gets happier it does its reaction. Returns when the scene is over
// (timeout, key press, or stroked enough).
static void strokePhase() {
  int fromX = -1000, fromY = 0;  // where the finger was when it last counted as moved
  uint32_t lastTouch = millis(), lastMove = 0, lastTrill = 0, lastBeat = millis(), previousMs = millis(), strokedMs = 0;
  uint32_t calmSince = 0;  // when its last reaction was over
  uint32_t nextHappy = FIRST_HAPPY_MS + esp_random() % 3 * BEAT_MS;
  int given = 0, reactionBeat = -1;     // -1: no reaction going on
  bool side = false, stroked = false;  // stroked: the finger moved since the last beat

  while (millis() - lastTouch < SCENE_IDLE_TIMEOUT_MS || millis() - lastBeat < BEAT_MS) {
    const uint32_t ms = millis();
    serviceTestCommands();
    keepRecording();
    if (newKeys())
      break;  // a key press ends the scene

    int x, y;
    if (readFinger(&x, &y) && insidePicture(x, y)) {
      lastTouch = ms;
      if (abs(x - fromX) + abs(y - fromY) >= MOVED_PX) {
        if (fromX >= 0)  // (the first touch is not a movement)
          lastMove = ms;
        fromX = x;
        fromY = y;
      }
    }
    const bool moving = lastMove && ms - lastMove < MOVING_MS;
    stroked |= moving;
    if (moving)
      strokedMs += ms - previousMs;
    previousMs = ms;
    if (moving && reactionBeat < 0 && ms - lastTrill >= TRILL_INTERVAL_MS) {
      lastTrill = ms;
      playTune("stroke", TUNE_STROKE);
    }

    if (ms - lastBeat >= BEAT_MS) {
      if (given && reactionBeat < 0 && ms - lastMove >= STOPPED_MS && ms - calmSince >= STOPPED_MS)
        break;
      lastBeat = ms;
      stepHearts();
      if (stroked) {
        showBubble(false);
      }
      side = !side;
      if (reactionBeat < 0 && strokedMs >= nextHappy) {
        nextHappy += NEXT_HAPPY_MS;
        given++;
        reactionBeat = 0;
        Serial.printf("[pet] stroked for %lu ms: %d\n", (unsigned long)strokedMs, given);
        makeHappier();
        if (given >= MOST_HAPPY) {
          playTune("win", TUNE_WIN);
          bigFinish();
          return;
        }
        playTune("happier", TUNE_HAPPY);
      }
      if (reactionBeat >= 0 && reactionBeat < REACTION_BEATS) {
        if (reactionBeat == 0)
          popReward();
        showReaction(reactionBeat++);
      } else {
        if (reactionBeat >= 0) {  // its reaction is just over: the stroking jingle again half a beat from now
          lastTrill = ms - TRILL_INTERVAL_MS + BEAT_MS / 2;
          calmSince = ms;
        }
        reactionBeat = -1;
        showCloseUp(faceA, stroked ? (fromX < LCD_X0 + LCD_PX / 2 ? -LEAN : LEAN) : 0, !stroked && side ? -1 : 0);
      }
      stroked = false;
    }
    delay(8);
  }
}

// One of its room pictures, at x, y.
static void showStep(Pose which, bool mirrored, int x, int y, uint32_t pose) {
  if (cancelled)
    return;
  uint32_t image = mem_read32(E, characterPoses + which * 4);
  if (!imageIs(image, 32, 32))
    image = pose;  // (a few characters do not have them all)
  setPetImage(record, image, x, y);
  if (mirrored)
    mem_write8(E, record + OBJ_FLAGS, FLAG_MIRRORED);
  paintRoom();
}

static void comeToTheScreen(uint32_t pose, uint32_t approach) {
  constexpr int HOP = 4, HANDS_UP_HOP = 6;
  for (int n = 0; n < 2 && arrival != STRAIGHT_OVER; n++) {
    if (arrival == SKIPS)
      showStep(SKIP, n != 0, MIDDLE_X, roomY - (n ? 0 : HOP), pose);
    else
      showStep(n ? IDLE_2 : IDLE, false, MIDDLE_X, roomY, pose);
    waitAnswering(BEAT_MS);
  }
  if (arrival == POPS_UP) {
    for (int below : {44, 20}) {
      if (cancelled)
        return;
      showCloseUp(faceA, 0, below);
      playTune("step", TUNE_STEP);
      waitAnswering(BEAT_MS);
    }
    return;
  }
  for (int n = 0; n < 2 && !cancelled; n++) {
    setPetImage(record, approach, APPROACH_X, APPROACH_Y);
    if (n)
      mem_write8(E, record + OBJ_FLAGS, FLAG_MIRRORED);
    paintRoom();
    playTune("step", TUNE_STEP);
    waitAnswering(BEAT_MS);
  }
  for (int n = 0; n < 2 && arrival == HANDS_UP && !cancelled; n++) {
    loadBig(n ? IDLE : JOY, n ? 0 : HANDS_UP_HOP);
    showBig();
    waitAnswering(BEAT_MS);
  }
}

// It turns round at the glass and walks off, its back to it, to where it stood in the room: a step a beat, on one foot and the other.
// There it turns to you and waves.
static void walkHome(uint32_t pose, int homeX) {
  constexpr int AT_THE_GLASS = 1, IN_THE_ROOM = 2, FRONT_Y = 68;
  for (int n = 0; n < AT_THE_GLASS && !cancelled; n++) {
    loadBig(BACK, n * 4, n & 1);
    showBig();
    playTune("step", TUNE_STEP);
    waitAnswering(BEAT_MS);
  }
  bigVisible = false;
  showBubble(bubbleVisible);
  const int frontY = max(FRONT_Y, roomY);
  for (int n = 1; n <= IN_THE_ROOM; n++) {
    const int x = MIDDLE_X + (homeX - MIDDLE_X) * n / IN_THE_ROOM, y = frontY + (roomY - frontY) * n / IN_THE_ROOM;
    if (cancelled)
      break;
    showStep(BACK, (n & 1) != 0, constrain(x, 0, 96), y - ((n & 1) ? 3 : 0), pose);
    playTune("step", TUNE_STEP);
    waitAnswering(BEAT_MS);
  }
  for (Pose wave : {JOY, IDLE, JOY}) {  // and waves
    showStep(wave, false, constrain(homeX, 0, 96), roomY, pose);
    waitAnswering(BEAT_MS);
  }
}

// The whole scene for the pet at `petRecord`. The game is paused for as long as it lasts.
static void run(uint32_t petRecord, int worn) {
  record = petRecord;
  const uint32_t pose = mem_read32(E, record);
  uint32_t exclamation, approach;
  const PetArt *art = petArt();
  if (!art || !findCloseUpFrames(*art, pose, &exclamation, &approach, &faceA, &faceB)) {
    Serial.println("[pet] this picture is not one of the game's characters");
    return;
  }
  if (!picturesReady()) {
    Serial.println("[pet] no memory");
    return;
  }
  uint8_t original[OBJECT_SIZE];
  for (int i = 0; i < OBJECT_SIZE; i++)
    original[i] = mem_read8(E, record + i);
  roomY = (int16_t)mem_read16(E, record + OBJ_Y);
  if (approach)
    Serial.printf("[pet] coming up: pose %06x, approach %06x, close-up %06x/%06x\n", (unsigned)pose, (unsigned)approach,
                  (unsigned)faceA, (unsigned)faceB);
  else
    Serial.printf("[pet] pose %06x has no close-up: it answers in the room\n", (unsigned)pose);

  cancelled = false;
  keysBefore = buttonsRead();
  audioSilence();
  loadSprites(*art);
  clearHearts();
  hlepc_get_tabs(&paletteHigh, &paletteLow);
  paletteBase = mem_read8(E, record + OBJ_PALETTE);
  paletteLoadedFor = pose;
  uint8_t paletteSaved[32];
  for (int n = 0; n < 16; n++) {
    const uint32_t slot = (uint32_t)(paletteBase + n) & 0xFF;
    paletteSaved[2 * n] = mem_read8(E, paletteHigh + slot);
    paletteSaved[2 * n + 1] = mem_read8(E, paletteLow + slot);
  }

  // what it wears is not drawn during the scene: it would stay behind in the room
  uint32_t wornImage[MAX_WORN];
  for (int i = 0; i < worn; i++) {
    const uint32_t r = record + (uint32_t)(i + 1) * OBJECT_SIZE + OBJ_IMAGE;
    wornImage[i] = mem_read32(E, r);
    mem_write16(E, r, 0);
    mem_write16(E, r + 2, 0);
  }

  // 1) it snaps to the middle of the room with the red "!" above it (the game's attention pose and mark)
  setPetImage(record, exclamation, MIDDLE_X, EXCLAMATION_Y);
  showMark(art->mark, MARK_X, MARK_Y);
  paintRoom();
  playTune("exclamation", TUNE_EXCLAMATION);  // the chirp plays exactly now, as the "!" appears
  waitAnswering(BEAT_MS);
  hideMark();
  if (approach) {
    arrival = another(arrival, ARRIVALS);
    Serial.printf("[pet] arrival %d\n", arrival);
    comeToTheScreen(pose, approach);
  } else {
    showStep(JOY, false, MIDDLE_X, roomY - 4, pose);
    playTune("step", TUNE_STEP);
    waitAnswering(BEAT_MS);
  }

  if (approach && !cancelled) {
    // 2) and it is at the screen: calm for a beat, then the happy face with its tune, in turns
    const bool speaks = makeBubble();
    bool touched = false;
    for (int beat = 0; beat < 6 && !cancelled && !touched; beat++) {
      if (beat == 1) {  // and says its greeting, until it is stroked
        showBubble(speaks);
        playTune("happy", TUNE_HAPPY);
      }
      showCloseUp((beat & 1) ? faceB : faceA, 0, 0);
      const uint32_t t0 = millis();
      while (!cancelled && !touched && millis() - t0 < BEAT_MS) {
        waitAnswering(10);
        int x, y;
        touched = beat && readFinger(&x, &y) && insidePicture(x, y);  // once it has said hello it can be stroked at any time
      }
    }

    // 3) it waits to be stroked
    if (!cancelled)
      strokePhase();
    clearHearts();
    showBubble(false);

    // 4) and it goes home
    walkHome(pose, (int16_t)(original[OBJ_X] | original[OBJ_X + 1] << 8));
  }

  if (cancelled) {
    static const JingleNote SILENCE[] = {{0, 1}};
    playTune("cancelled", SILENCE);
    Serial.println("[pet] C: stopped");
  }
  showBubble(false);

  bigVisible = false;

  // the Tamagotchi is exactly where the game had it
  hideMark();
  for (int i = 0; i < OBJECT_SIZE; i++)
    mem_write8(E, record + i, original[i]);
  for (int i = 0; i < worn; i++) {
    const uint32_t r = record + (uint32_t)(i + 1) * OBJECT_SIZE + OBJ_IMAGE;
    mem_write16(E, r, (uint16_t)(wornImage[i] & 0xFFFF));
    mem_write16(E, r + 2, (uint16_t)(wornImage[i] >> 16));
  }
  for (int n = 0; n < 16; n++) {
    const uint32_t slot = (uint32_t)(paletteBase + n) & 0xFF;
    mem_write8(E, paletteHigh + slot, paletteSaved[2 * n]);
    mem_write8(E, paletteLow + slot, paletteSaved[2 * n + 1]);
  }
  clearHearts();
  paintRoom();
  while (buttonsRead() & (KEY_A | KEY_B | KEY_C))
    delay(10);
  buttonsClear();
  emuReanchorClock();  // the game goes on from where it was
  needLift = true;
  Serial.println("[pet] back in the room");
}

}  // namespace scene

// ==== in the room: rubbing makes hearts, a tap or a long press starts the scene =========================================

bool pettingOn() {
  return PETTING_FEATURE && boardModOn(MOD_TAP_TO_PET);
}

void pettingBegin() {
  displaySetOverlay(blendOverlay, &overlayVisible);
  if (!PETTING_FEATURE) {
    touchSleep();  // it scans at full rate from power-on
    Serial.println("[touch] controller put to sleep (petting is switched off)");
  } else if (game.configRow != CONFIG_PLUS_COLOR) {
    touchSleep();  // not used by the other games, but it scans at full rate from power-on
    Serial.println("[touch] controller put to sleep (not used by these games)");
  } else {
    touchAwake = true;
    Serial.println("[touch] left on: tap, hold or rub the picture to pet the Tamagotchi (Plus Color)");
  }
}

void pettingPoll() {
  if (!PETTING_FEATURE || game.configRow != CONFIG_PLUS_COLOR || !touchAvailable())
    return;
  static uint32_t lastPoll = 0, lastBeat = 0;
  const uint32_t ms = millis();

  if (!panelOn() || !pettingOn()) {  // the handheld's screen is off, or the mod is: nothing to rub, the touch chip sleeps
    if (touchAwake) {
      touchSleep();
      touchAwake = false;
    }
    if (heartsVisible)
      clearHearts();
    return;
  }
  if (!touchAwake) {
    touchWake();
    touchAwake = true;
    touchReadyAt = ms + TOUCH_WAKE_SETTLE_MS;  // wake-up is a reset pulse: the chip needs a moment
    lastPoll = ms;
    Serial.println("[pet] touch chip awake");
    return;
  }
  if ((int32_t)(ms - touchReadyAt) < 0)
    return;

  static StrokeTracker tracker;
  static int fingerX = 0, fingerY = 0, downX = 0, downY = 0, maxMove = 0;
  static uint32_t downAt = 0, lastSeen = 0;
  static bool wasDown = false, longDone = false, startScene = false;

  if (ms - lastPoll >= POLL_INTERVAL_MS) {
    lastPoll = ms;
    int x, y;
    bool stroke = false, touching = readFinger(&x, &y);
    if (touching) {
      lastSeen = ms;
    } else if (lastSeen && ms - lastSeen < LIFTED_MS && (wasDown || needLift)) {  // the chip lost it for a moment
      touching = true;
      x = fingerX;
      y = fingerY;
    }
    if (needLift) {
      if (!touching)
        needLift = false;
      touching = false;
    }
    if (touching && insidePicture(x, y)) {
      fingerX = x;
      fingerY = y;
      stroke = tracker.update(x, ms);
    } else {
      tracker.lift();
    }
    const bool down = tracker.down;

    // A quick touch that barely moves is a tap; a finger held still is a long press.
    if (down && !wasDown) {
      downAt = ms;
      downX = fingerX;
      downY = fingerY;
      maxMove = 0;
    }
    if (down)
      maxMove = max(maxMove, abs(fingerX - downX) + abs(fingerY - downY));
    if (!down)
      longDone = false;
    bool longPress =
        down && !longDone && ms - downAt >= LONG_PRESS_MS && maxMove < TAP_MAX_MOVE_PX && tracker.reversals == 0;
    if (longPress)
      longDone = true;
    const bool tapped =
        (!down && wasDown && lastSeen - downAt < TAP_MAX_MS && maxMove < TAP_MAX_MOVE_PX && tracker.reversals == 0) ||
        testTap;
    testTap = false;
    wasDown = down;
    if (testLongPress) {
      longPress = true;
      testLongPress = false;
    }

    uint32_t record;
    int worn;
    const bool canPlay = findPetRecord(&record, &worn) && !needsCare();
    if (tapped || longPress) {
      startScene = canPlay;
      if (!canPlay && atHome()) {  // (in the menus, shops and games a touch does nothing at all)
        Serial.println("[pet] touch: it can't come now (garden, asleep, ill or hungry)");
        playTune("cannot", TUNE_CANNOT);
      }
    }
    if (!canPlay) {  // nothing floats over another screen
      startScene = false;
      if (heartsVisible)
        clearHearts();
    }
    if (startScene && !hlepc_drawing(E)) {  // (a drawing of the game's own is let finish first)
      startScene = false;
      scene::run(record, worn);
      wasDown = down;
      lastPoll = lastSeen = millis();
      return;
    }
    const bool rubbing = down && tracker.recentReversals(ms, RUB_WINDOW_MS) >= RUB_MIN_REVERSALS &&
                         ms - tracker.lastReversal < RUB_LAST_REVERSAL_MS;
    if (canPlay && rubbing && stroke)
      countStroke();
    if (canPlay && rubbing && petArt() && picturesReady())
      loadSprites(*petArt());
    if (canPlay && rubbing && (!heartsVisible || ms - lastBeat >= BEAT_MS)) {  // the first ones come at once, the others on the beat
      static bool right = false;
      stepHearts();
      right = !right;
      spawnHeart((int16_t)mem_read16(E, record + OBJ_X) + (right ? 20 : -4), (int16_t)mem_read16(E, record + OBJ_Y) - 14);
      lastBeat = ms;
    }
  }
  if (heartsVisible && ms - lastBeat >= BEAT_MS) {
    lastBeat = ms;
    stepHearts();
  }
}

// ==== diagnostics ===================================================================================================

void pettingDumpObjects() {
  uint32_t countAddress = 0, table = 0;
  hlepc_get_cfg(&countAddress, &table);
  if (!table) {
    Serial.println("[obj] no config yet");
    return;
  }
  const int count = mem_read8(E, countAddress);
  Serial.printf("[obj] count %d (table %x)\n", count, (unsigned)table);
  for (int i = 0; i < count && i < 40; i++) {
    const uint32_t r = table + (uint32_t)i * OBJECT_SIZE, image = mem_read32(E, r);
    const uint8_t *header = image >= ROM_IMAGE_LO && image < ROM_IMAGE_HI ? rom_ptr(E, image & ROM_IMAGE_MASK) : NULL;
    Serial.printf("[obj] %2d img %06x x %4d y %4d w %3d h %3d pal %02x flg %02x frame %04x", i, (unsigned)image,
                  (int16_t)mem_read16(E, r + OBJ_X), (int16_t)mem_read16(E, r + OBJ_Y), mem_read8(E, r + OBJ_WIDTH),
                  mem_read8(E, r + OBJ_HEIGHT), mem_read8(E, r + OBJ_PALETTE), mem_read8(E, r + OBJ_FLAGS),
                  mem_read16(E, r + OBJ_FRAME));
    if (header)
      Serial.printf("  [hdr w %d h %d pal %d flg %02x frames %d]", header[0], header[1], header[2], header[3],
                    header[4]);
    Serial.println();
  }
}
