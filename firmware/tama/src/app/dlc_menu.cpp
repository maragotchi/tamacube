#include "dlc_menu.h"

#include <SD.h>
#include <dirent.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <ff.h>
extern "C" {
#include <esp32s3/rom/tjpgd.h>
}

#include "app.h"
#include "audio.h"
#include "buttons.h"
#include "dlc.h"
#include "game.h"
#include "lifecycle.h"
#include "menus.h"
#include "ui.h"
#include "version.h"
#include <board_menu_look.h>

// The positions, colours and pieces are TamaBoard's board_menu_look.h, as in the menu these lists open from.
constexpr int ROW_H = MENU_LIST_ROW_H;
constexpr int LIST_TOP = MENU_ROW_TOP, LIST_ROWS = MENU_LIST_ROWS;  // categories and installed items: the whole sheet
struct ItemLayout {
  int pictureY, pictureScale, listTop, rowH, rows;  // items: below the picture
};
constexpr ItemLayout ITEM_LAYOUT = {112, 1, 216, ROW_H, 4};  // room for a 32 x 30 picture at three times its size
constexpr ItemLayout PIERCE_LAYOUT = {112, 2, 216, ROW_H, 4};  // a Deco Pierce's 128 x 28 name banner at twice its size
constexpr ItemLayout BIG_PICTURE_LAYOUT = {104, 3, 320, ROW_H, 1};  // the picture is the point: the sheet's whole width, and under it the one name
constexpr int THUMB_MAX_W = 128, THUMB_MAX_H = 128, SMALL_THUMB = 32, SMALL_THUMB_SCALE = 3;
constexpr int MEDIUM_THUMB = 46, MEDIUM_THUMB_SCALE = 2;  // the 4U's taller characters, in the room above the list
constexpr size_t JPEG_WORK_BYTES = 3100;
constexpr int NAME_CHARS = 56;
constexpr int MAX_ITEMS = 512;
constexpr uint32_t PICTURE_AFTER_MS = 160;                       // the picture loads once the list has stopped moving
constexpr uint32_t NOTE_SHOWN_MS = 2200;

// The Download screen shares its picture with every other STANDBY screen of the game; only where its code waits differs. That address is
// this ROM's own, so the bytes around it are checked first: another ROM simply gets no automatic menu, and still has the hold-C row.
struct DownloadWait {
  uint32_t pc;
  uint8_t code[32];  // the bytes from 16 before pc
};
static const DownloadWait PS_DOWNLOAD_WAIT = {0x02501F32u, {0x40, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                            0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x51, 0xc0, 0xc4, 0x6d, 0x44, 0x24, 0x44, 0xa5, 0x04, 0x68}};
static const DownloadWait IDL_DOWNLOAD_WAIT = {0x024CD758u, {0x45, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                             0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x01, 0xc0, 0x03, 0xc1, 0x84, 0x6e, 0x44, 0x24, 0x44, 0xa5}};  // the English ROM
static const DownloadWait ID_DOWNLOAD_WAIT = {0x00C933ACu, {0x40, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x01, 0xc0, 0x01, 0xc1, 0x44, 0x6f, 0x44, 0x24, 0x44, 0xa5}};
static const DownloadWait FOURU_PLUS_DOWNLOAD_WAIT = {0x024FA4BEu, {0x40, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x50, 0xc0, 0xc4, 0x6e, 0x44, 0x24, 0x44, 0xa5, 0x04, 0x68}};
static const DownloadWait FOURU_DOWNLOAD_WAIT = {0x024CA7BEu, {0x40, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x54, 0xc0, 0x04, 0x6e, 0x44, 0x24, 0x44, 0xa5, 0x04, 0x68}};
static const DownloadWait IDL_15_DOWNLOAD_WAIT = {0x024BFE36u, {0x45, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x01, 0xc0, 0x03, 0xc1, 0x84, 0x6e, 0x44, 0x24, 0x44, 0xa5}};
static const DownloadWait IDL_SPACEY_DOWNLOAD_WAIT = {0x024C41A2u, {0x45, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x01, 0xc0, 0x03, 0xc1, 0x84, 0x6e, 0x44, 0x24, 0x44, 0xa5}};
static const DownloadWait ID_MELODY_DOWNLOAD_WAIT = {0x00C94FF8u, {0x45, 0x1b, 0x04, 0x6c, 0x15, 0x2e, 0x14, 0x3c, 0x14, 0x30, 0x04, 0x68, 0x05, 0x1a, 0x80, 0x00,
                                                  0x54, 0x30, 0x04, 0x68, 0xfd, 0x18, 0x01, 0xc0, 0x01, 0xc1, 0x44, 0x6f, 0x44, 0x24, 0x44, 0xa5}};
constexpr uint32_t SAMPLE_EVERY_MS = 100;
constexpr int WINDOW_SAMPLES = 10, HITS_TO_OPEN = 5;  // interrupts take the code away from there about a quarter of the time
constexpr int QUIET_SAMPLES_TO_REARM = 20;            // after the menu closes it stays shut until the game has left that screen

struct Category {
  const char *label, *folder;
  int store, secondStore;  // the stores it fills: a VDP pierce takes a destination and recipes. No store: Deco Pierces (dlc.h)
  const ItemLayout *layout;
  bool fridge;  // food: what is marked for the home goes in the fridge instead, one store for meals and snacks (m!x, Meets, On)
};
static bool isDeco(const Category &category) {  // .bin files that are plugged in, not installed
  return category.store < 0;
}
static const char UNLINK_ROW[] = "Unlink the pierce";  // before the Deco Pierces, while the game has one linked: it takes one at a time
static const Category PS_CATEGORIES[] = {
    {"Games", "/dlc/Games", DLC_GAMES, -1, &ITEM_LAYOUT},
    {"VDP Pierces", "/dlc/VDP Pierces", DLC_DESTINATIONS, DLC_RECIPES, &ITEM_LAYOUT},
    {"Deco Pierces", "/dlc/Deco Pierces", -1, -1, &PIERCE_LAYOUT},
    {"Meals", "/dlc/Meals", DLC_MEALS, -1, &ITEM_LAYOUT},
    {"Snacks", "/dlc/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT},
    {"Clothing", "/dlc/Clothing", DLC_CLOTHING, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
    {"Items", "/dlc/Items", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Wallpapers", "/dlc/Wallpapers", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Destinations", "/dlc/Destinations", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
    {"Recipes", "/dlc/Recipes", DLC_RECIPES, -1, &ITEM_LAYOUT},  // for cooking with a friend; the parts of a VDP pierce share the store
    {"Stamp Cards", "/dlc/Stamp Cards", DLC_STAMPS, -1, &ITEM_LAYOUT},
};
static const Category IDL_CATEGORIES[] = {
    {"Games", "/dlc_idl/Games", DLC_GAMES, -1, &ITEM_LAYOUT},
    {"Meals", "/dlc_idl/Meals", DLC_MEALS, -1, &ITEM_LAYOUT},
    {"Snacks", "/dlc_idl/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT},
    {"Clothing", "/dlc_idl/Clothing", DLC_CLOTHING, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc_idl/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
    {"Items", "/dlc_idl/Items", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Daily Items", "/dlc_idl/Daily Items", DLC_DAILY_ITEMS, -1, &ITEM_LAYOUT},
    {"Seeds", "/dlc_idl/Seeds", DLC_DAILY_ITEMS, -1, &ITEM_LAYOUT},  // seeds and daily items share a store
    {"Wallpapers", "/dlc_idl/Wallpapers", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Destinations", "/dlc_idl/Destinations", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
    {"Letters", "/dlc_idl/Letters", DLC_LETTERS, -1, &ITEM_LAYOUT},
};
static const Category ID_CATEGORIES[] = {
    {"Games", "/dlc_id/Games", DLC_GAMES, -1, &ITEM_LAYOUT},
    {"Destinations", "/dlc_id/Destinations", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
    {"Meals", "/dlc_id/Meals", DLC_MEALS, -1, &ITEM_LAYOUT},
    {"Snacks", "/dlc_id/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT},
    {"Toys", "/dlc_id/Toys", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Letters", "/dlc_id/Letters", DLC_LETTERS, -1, &ITEM_LAYOUT},
    {"Interior", "/dlc_id/Interior", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Outfits", "/dlc_id/Outfits", DLC_CLOTHING, -1, &ITEM_LAYOUT},
    {"Backdrops", "/dlc_id/Backdrops", DLC_BACKDROPS, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc_id/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
};
static const Category FOURU_CATEGORIES[] = {
    {"Game Center", "/dlc_4u/Game Center", DLC_GAMES, -1, &BIG_PICTURE_LAYOUT},
    {"Meals", "/dlc_4u/Meals", DLC_MEALS, -1, &ITEM_LAYOUT},
    {"Snacks", "/dlc_4u/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT},
    {"Clothes", "/dlc_4u/Clothes", DLC_CLOTHING, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc_4u/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
    {"Interior", "/dlc_4u/Interior", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Door Icon", "/dlc_4u/Door Icon", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
    {"TamaDepa", "/dlc_4u/TamaDepa", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Decorations", "/dlc_4u/Decorations", DLC_DECORATIONS, -1, &BIG_PICTURE_LAYOUT},
    {"Coupon", "/dlc_4u/Coupon", DLC_COUPONS, -1, &BIG_PICTURE_LAYOUT},
    {"Bingo", "/dlc_4u/Bingo", DLC_BINGO, -1, &BIG_PICTURE_LAYOUT},
    {"Gashapon", "/dlc_4u/Gashapon", DLC_GASHAPON, -1, &ITEM_LAYOUT},
    {"Characters", "/dlc_4u/Characters", DLC_CHARACTERS, -1, &ITEM_LAYOUT},
};
// The m!x, the Meets and the On: the folders are where the web page puts them, but every file is listed by its record, wherever it is
// (lookForOthers). Until 0.9.12 the m!x had a folder Food for all food, and its accessories were in Items.
static const Category MIX_CATEGORIES[] = {
    {"Games", "/dlc_mix/Games", DLC_GAMES, -1, &ITEM_LAYOUT},
    {"Meals", "/dlc_mix/Meals", DLC_MEALS, -1, &ITEM_LAYOUT, true},
    {"Snacks", "/dlc_mix/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT, true},
    {"Items", "/dlc_mix/Items", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc_mix/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
    {"Rooms", "/dlc_mix/Rooms", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Destinations", "/dlc_mix/Destinations", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
};
static const Category MEETS_CATEGORIES[] = {
    {"Games", "/dlc_meets/Games", DLC_GAMES, -1, &ITEM_LAYOUT},
    {"Meals", "/dlc_meets/Meals", DLC_MEALS, -1, &ITEM_LAYOUT, true},
    {"Snacks", "/dlc_meets/Snacks", DLC_SNACKS, -1, &ITEM_LAYOUT, true},
    {"Items", "/dlc_meets/Items", DLC_ITEMS, -1, &ITEM_LAYOUT},
    {"Accessories", "/dlc_meets/Accessories", DLC_ACCESSORIES, -1, &ITEM_LAYOUT},
    {"Rooms", "/dlc_meets/Rooms", DLC_WALLPAPERS, -1, &BIG_PICTURE_LAYOUT},
    {"Destinations", "/dlc_meets/Destinations", DLC_DESTINATIONS, -1, &ITEM_LAYOUT},
};
static bool listsByRecord() {
  return gameIsMix() || game.isMeets;
}
static const Category *categories = PS_CATEGORIES;
static int categoryCount = 0;

// ---- the folders on the card -------------------------------------------------------------------------------------------------------

static void makeFolder(const char *path) {
  if (!SD.exists(path) && SD.mkdir(path))
    Serial.printf("[dlc] made %s\n", path);
}

static void makeCategoryFolders(const char *root, const Category *list, int count) {
  makeFolder(root);
  for (int i = 0; i < count; i++)
    makeFolder(list[i].folder);
}

void dlcMakeFolders() {
  static bool made = false;  // once a boot: the game list scans the card each time it opens
  if (made)
    return;
  made = true;
  // The last folders made below there: the card has them all, and looking at each of the ~50 took 2.5 s off the first opening of
  // the game list (20 November). A folder taken away by hand comes back once these two are gone too.
  if (SD.exists("/pix_camera") && SD.exists("/dlc_4u/Characters") && SD.exists("/dlc_meets/Destinations"))
    return;
  makeCategoryFolders("/dlc", PS_CATEGORIES, sizeof PS_CATEGORIES / sizeof PS_CATEGORIES[0]);
  makeCategoryFolders("/dlc_idl", IDL_CATEGORIES, sizeof IDL_CATEGORIES / sizeof IDL_CATEGORIES[0]);
  makeCategoryFolders("/dlc_id", ID_CATEGORIES, sizeof ID_CATEGORIES / sizeof ID_CATEGORIES[0]);
  makeCategoryFolders("/dlc_4u", FOURU_CATEGORIES, sizeof FOURU_CATEGORIES / sizeof FOURU_CATEGORIES[0]);
  makeCategoryFolders("/dlc_mix", MIX_CATEGORIES, sizeof MIX_CATEGORIES / sizeof MIX_CATEGORIES[0]);
  makeCategoryFolders("/dlc_meets", MEETS_CATEGORIES, sizeof MEETS_CATEGORIES / sizeof MEETS_CATEGORIES[0]);
  makeFolder("/dlc_smart");
  makeFolder("/figures");
  makeFolder("/pix_camera");
}

// ---- drawing -----------------------------------------------------------------------------------------------------------------

static void moveSelection(int *selected, int *scroll, int count, int rows, uint8_t events) {  // one row down or up (menuStep)
  *selected = menuStep(*selected, events, count);
  *scroll = menuLookScroll(*selected, rows, count);  // the selection in the middle row, as in every list
}

// ---- the picture in a download -----------------------------------------------------------------------------------------------

static uint16_t *thumb = NULL;
static int thumbW = 0, thumbH = 0;

struct JpegInput {
  const uint8_t *data;
  size_t size, at;
};

static UINT jpegRead(JDEC *jd, BYTE *out, UINT want) {
  JpegInput *in = (JpegInput *)jd->device;
  const size_t n = min<size_t>(want, in->size - in->at);
  if (out)
    memcpy(out, in->data + in->at, n);
  in->at += n;
  return (UINT)n;
}

static UINT jpegWrite(JDEC *, void *bitmap, JRECT *rect) {
  const uint8_t *rgb = (const uint8_t *)bitmap;
  for (int y = rect->top; y <= rect->bottom; y++) {
    for (int x = rect->left; x <= rect->right; x++, rgb += 3) {
      if (x < THUMB_MAX_W && y < THUMB_MAX_H)
        thumb[y * THUMB_MAX_W + x] = uiRgb(rgb[0], rgb[1], rgb[2]);
    }
  }
  return 1;
}

// The 4U's files are the record alone, with no JPEG around it: the picture is the item's own sprite. Width, height, highest colour, flags, the
// big-endian palette with its marker 0x01FF first, then the pixels: 4 bits each, low nibble first, up to 16 colours, else 8. Red and blue are swapped
// in the palette's words, and entry 1 being pure green means colour 0 is transparent. As in tamaemu's launcher and tools/dlc_bin_extract.
constexpr size_t SPRITE_SEARCH_FROM = 0x60;
constexpr int SPRITE_MAX_CHAIN = 128;

static uint16_t readBe16(const uint8_t *p) {
  return (uint16_t)(p[0] << 8 | p[1]);
}

static size_t spriteBytes(const uint8_t *p, size_t n, size_t at) {
  if (at + 8 > n - 2)
    return 0;
  const unsigned w = p[at], h = p[at + 1], top = p[at + 2];
  const uint16_t marker = readBe16(p + at + 4);
  if (w < 4 || w > 160 || h < 4 || h > 160 || top < 1 || !(marker == 0x01FF || (listsByRecord() && marker == 0x00FF)))  // (0x00FF: rooms made by hand)
    return 0;
  const size_t bytes = 4 + 2 * (top + 1) + (top <= 16 ? (w * h + 1) / 2 : w * h);
  return at + bytes <= n - 2 ? bytes : 0;
}

// The first sprite: of a whole chain of length-prefixed ones if there is one, else the first that stands alone.
static size_t findSprite(const uint8_t *p, size_t n) {
  if (n < 0x70)
    return 0;
  for (size_t at = SPRITE_SEARCH_FROM; at + 2 <= n - 2; at += 2) {
    const unsigned count = readBe16(p + at);
    if (count < 1 || count > SPRITE_MAX_CHAIN)
      continue;
    size_t o = at + 2, first = 0;
    bool ok = true;
    for (unsigned i = 0; i < count && ok; i++) {
      if (o + 2 > n - 2) {
        ok = false;
        break;
      }
      const size_t block = readBe16(p + o), bytes = spriteBytes(p, n, o + 2);
      ok = block >= 12 && o + 2 + block <= n - 2 && bytes && block >= bytes && block < bytes + 96;
      if (ok && !first)
        first = o + 2;
      o += 2 + block;
    }
    if (ok && first)
      return first;
  }
  for (size_t at = SPRITE_SEARCH_FROM; at + 8 <= n - 2; at++) {
    if (spriteBytes(p, n, at))
      return at;
  }
  return 0;
}

static void decodeSprite(const uint8_t *p, size_t n) {
  const size_t at = findSprite(p, n);
  if (!at || p[at] > THUMB_MAX_W || p[at + 1] > THUMB_MAX_H)
    return;
  const int w = p[at], h = p[at + 1], top = p[at + 2];
  const uint8_t *palette = p + at + 4, *pixels = palette + 2 * (top + 1);
  const bool keyed = readBe16(palette + 2) == 0x07E0;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const int k = y * w + x;
      const int v = top <= 16 ? ((k & 1) ? pixels[k / 2] >> 4 : pixels[k / 2] & 15) : pixels[k];
      uint16_t out = uiRgb(255, 255, 255);
      if (!(v == 0 && keyed) && v + 1 <= top) {
        const uint16_t c = readBe16(palette + 2 * (v + 1));
        out = uiRgb((c & 31) << 3, ((c >> 5) & 63) << 2, ((c >> 11) & 31) << 3);
      }
      thumb[y * THUMB_MAX_W + x] = out;
    }
  }
  thumbW = w;
  thumbH = h;
}

// A Deco Pierce's picture is its name banner: the sprite of the chip's one record of type 0x81, category 0x29.
static void decodePierceBanner(const uint8_t *p, size_t n) {
  for (size_t at = 0; at + 0x60 <= n; at++) {
    if (p[at] != 'T' || memcmp(p + at, "TAMAGO", 6))
      continue;
    const size_t length = (size_t)p[at + 0x48] << 24 | (size_t)p[at + 0x49] << 16 | (size_t)p[at + 0x4A] << 8 | p[at + 0x4B];
    if (length < 0x60 || length > n - at)
      continue;
    if (p[at + 0x4E] == 0x81 && p[at + 0x50] == 0x29) {
      decodeSprite(p + at, length);
      return;
    }
    at += length - 1;
  }
}

constexpr size_t PICTURE_FILE_MAX = 0x100000;

static void loadThumb(const char *path) {
  thumbW = thumbH = 0;
  if (!thumb)
    return;
  File f = SD.open(path, FILE_READ);
  if (!f)
    return;
  const size_t size = f.size(), nameLength = strlen(path);
  uint8_t start[6] = {};
  f.read(start, sizeof start);
  f.seek(0);
  const bool deco = !strncmp(path, "/dlc/Deco Pierces/", 18);  // a whole chip, whatever it starts with
  const bool recordAlone = !deco && !memcmp(start, "TAMAGO", 6), jpeg = !deco && start[0] == 0xFF && start[1] == 0xD8;
  const bool pierceChip = nameLength > 4 && !strcasecmp(path + nameLength - 4, ".bin") && !gameIs4U() && !recordAlone && !jpeg;
  uint8_t *data = size && size <= PICTURE_FILE_MAX ? (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
  uint8_t *work = (uint8_t *)heap_caps_malloc(JPEG_WORK_BYTES, MALLOC_CAP_SPIRAM);
  if (data && pierceChip) {
    if (f.read(data, size) == size)
      decodePierceBanner(data, size);
  } else if (data && (recordAlone || (gameIs4U() && !jpeg))) {
    if (f.read(data, size) == size)
      decodeSprite(data, size);
  } else if (data && work && f.read(data, size) == size) {
    JpegInput input = {data, size, 0};
    JDEC jd;
    if (jd_prepare(&jd, jpegRead, work, JPEG_WORK_BYTES, &input) == JDR_OK && jd.width <= THUMB_MAX_W && jd.height <= THUMB_MAX_H &&
        jd_decomp(&jd, jpegWrite, 0) == JDR_OK) {
      thumbW = jd.width;
      thumbH = jd.height;
    }
  }
  f.close();
  free(data);
  free(work);
}

static void drawThumb(uint16_t *canvas, const ItemLayout &layout) {
  if (!thumbW)
    return;
  const int room = layout.listTop - layout.pictureY;
  int scale = thumbW <= SMALL_THUMB && thumbH <= SMALL_THUMB ? SMALL_THUMB_SCALE
              : thumbW <= MEDIUM_THUMB && thumbH <= MEDIUM_THUMB ? MEDIUM_THUMB_SCALE
                                                                 : layout.pictureScale;
  while (scale > 1 && thumbH * scale > room * 5 / 4)
    scale--;
  const int rows = min(thumbH, room / scale), firstRow = (thumbH - rows) / 2;  // a room of 128 x 128 at twice its size: all but a strip at its top and bottom
  const int x0 = thumbW * scale > MENU_RIGHT - MENU_LEFT ? MENU_SHEET_X + (MENU_SHEET_W - thumbW * scale) / 2 : MENU_LEFT;
#ifdef TAMA_BOARD_LCD154
  uiPicture(x0, layout.pictureY, thumbW * scale, rows * scale, [scale, firstRow](int x, int y) { return thumb[(size_t)(firstRow + y / scale) * THUMB_MAX_W + x / scale]; });
#else
  for (int y = 0; y < rows * scale; y++) {
    if (layout.pictureY + y < uiClipTop() || layout.pictureY + y >= uiClipBottom())
      continue;  // (only the rows being drawn: ui.h)
    uint16_t *row = canvas + (size_t)(layout.pictureY + y) * UI_W + x0;
    const uint16_t *src = thumb + (size_t)(firstRow + y / scale) * THUMB_MAX_W;
    for (int x = 0; x < thumbW * scale; x++)
      row[x] = src[x / scale];
  }
#endif
}

// ---- what is on the card -----------------------------------------------------------------------------------------------------

static char (*itemNames)[NAME_CHARS] = NULL;
static int itemCount = 0;

static int compareNames(const void *a, const void *b) {
  return strcasecmp((const char *)a, (const char *)b);
}

static const char *itemExtension() {
  return gameIs4U() ? ".bin" : ".jpg";
}

static bool hasExtension(const char *name, const char *extension) {
  const size_t n = strlen(name);
  return n > 4 && !strcasecmp(name + n - 4, extension) && name[0] != '.';
}

static bool isJpeg(const char *name) {
  return hasExtension(name, itemExtension());
}

// The items of a category, sorted: a pierce is a folder, anything else a file (its name kept without ".jpg"). Reads the folder directly:
// SD's openNextFile opens each file by path, which searches the folder again every time, 9 s for 295 wallpapers.
// `pierces`: a pierce put in as one loose file gets a folder of its own name, poopy.jpg -> poopy/poopy.jpg (the owner, 8 December,
// issue #4: an old VDP is a single destination file).
constexpr int MAX_LOOSE = 16;  // moved per visit; any more are moved the next time
// `extension`, `folders`: Deco Pierces are .bin files, and a folder there is not an item.
static int scanItems(const char *folder, bool pierces, const char *extension, bool folders) {  // returns the entries passed (the loading bar's count)
  itemCount = 0;
  int seen = 0;
  char path[NAME_CHARS + 8];
  snprintf(path, sizeof path, "/sd%s", folder);
  DIR *dir = opendir(path);
  if (!dir)
    return 0;
  static char loose[MAX_LOOSE][NAME_CHARS];
  int looseCount = 0;
  while (itemCount < MAX_ITEMS) {
    const struct dirent *entry = readdir(dir);
    if (!entry)
      break;
    menuLoadingStep(++seen, itemCount);
    const bool isFolder = entry->d_type == DT_DIR;
    if (isFolder ? folders && entry->d_name[0] != '.' : hasExtension(entry->d_name, extension)) {
      strlcpy(itemNames[itemCount], entry->d_name, NAME_CHARS);
      if (!isFolder) {
        itemNames[itemCount][strlen(itemNames[itemCount]) - 4] = 0;
        if (pierces && looseCount < MAX_LOOSE && strlen(entry->d_name) < NAME_CHARS)
          strlcpy(loose[looseCount++], entry->d_name, NAME_CHARS);
      }
      itemCount++;
    }
  }
  closedir(dir);  // moved after the listing: not while the folder is being read
  for (int i = 0; i < looseCount; i++) {
    char into[2 * NAME_CHARS + 24], from[2 * NAME_CHARS + 24], to[3 * NAME_CHARS + 24];
    snprintf(into, sizeof into, "%s/%.*s", folder, (int)strlen(loose[i]) - 4, loose[i]);
    snprintf(from, sizeof from, "%s/%s", folder, loose[i]);
    snprintf(to, sizeof to, "%s/%s", into, loose[i]);
    if (!SD.exists(into))
      SD.mkdir(into);
    const bool moved = !SD.exists(to) && SD.rename(from, to);
    Serial.printf("[dlc] %s -> %s: %s\n", from, to, moved ? "moved" : "left where it is");
  }
  qsort(itemNames, itemCount, NAME_CHARS, compareNames);
  if (pierces) {  // a loose file that couldn't be moved beside the folder of its name: listed once
    int kept = 0;
    for (int i = 0; i < itemCount; i++) {
      if (!kept || strcasecmp(itemNames[i], itemNames[kept - 1]))
        memmove(itemNames[kept++], itemNames[i], NAME_CHARS);
    }
    itemCount = kept;
  }
  return seen;
}

// Downloads also lie together in one folder for each game, folders in it, whatever they are: each is listed with its own kind, by its record.
// Reading them all takes the card a while (a full set is 950 files), so what each one is is kept on the card, in KINDS_FILE of the game's folder.
struct OtherItem {
  char *path;
  int8_t category;
  bool listed;  // in the list that is open
};
struct OtherKind {
  uint32_t key;      // the file's path, size and date in one number
  int32_t category;  // -1: nothing this game takes
};
static OtherItem *others = NULL;
static OtherKind *otherKinds = NULL;  // only while the folder is looked through
static int otherCount = 0, kindCount = 0, kindsKnown = 0;
static bool othersLooked = false;  // since the menu was opened
constexpr int MAX_OTHERS = 1500, OTHERS_DEPTH = 3;
constexpr const char *KINDS_FILE = "/.kinds";
constexpr size_t OTHER_FILE_MAX = 128 * 1024;

static const char *otherFolder() {
  return gameIsMix()    ? "/dlc/MIX"
         : game.isMeets ? "/dlc/MEETS"
         : gameIsIdl() ? "/dlc/IDL"
         : gameIsId()  ? "/dlc/ID"
         : gameIs4U()  ? (!strcmp(E->dev.name, "4u-plain") ? "/dlc/4U" : "/dlc/4UPLUS")
                       : "/dlc/PS";
}

static void kindsPath(char *out, size_t size) {
  const char *first = categories[0].folder;  // "/dlc_idl/Games"
  snprintf(out, size, "%.*s%s", (int)(strrchr(first, '/') - first), first, KINDS_FILE);
}

static uint32_t kindsVersion() {  // another firmware, or the other 4U: looked at again
  return esp_rom_crc32_le(esp_rom_crc32_le(0, (const uint8_t *)TAMA_EMU32_VERSION, strlen(TAMA_EMU32_VERSION)), (const uint8_t *)otherFolder(), strlen(otherFolder()));
}

static void readKinds() {
  char path[40];
  kindsPath(path, sizeof path);
  kindCount = kindsKnown = 0;
  File f = SD.open(path, FILE_READ);
  uint32_t version = 0;
  if (f && f.read((uint8_t *)&version, 4) == 4 && version == kindsVersion())
    kindCount = kindsKnown = (int)(f.read((uint8_t *)otherKinds, MAX_OTHERS * sizeof *otherKinds) / sizeof *otherKinds);
  if (f)
    f.close();
}

static void writeKinds() {
  char path[40];
  kindsPath(path, sizeof path);
  File f = SD.open(path, FILE_WRITE);
  if (!f)
    return;
  const uint32_t version = kindsVersion();
  const size_t bytes = kindCount * sizeof *otherKinds;
  const bool ok = f.write((const uint8_t *)&version, 4) == 4 && f.write((const uint8_t *)otherKinds, bytes) == bytes;
  f.close();
  if (!ok)
    SD.remove(path);
}

static int categoryOfFile(const char *drivePath, uint32_t size) {  // read with one walk along its path, where SD.open takes three
  if (!size || size > OTHER_FILE_MAX)
    return -1;
  FIL *f = (FIL *)heap_caps_malloc(sizeof(FIL), MALLOC_CAP_SPIRAM);
  uint8_t *data = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  UINT got = 0;
  bool later = false;
  int store = -1, found = -1;
  if (f && data && f_open(f, drivePath, FA_READ) == FR_OK) {
    if (f_read(f, data, size, &got) == FR_OK && got == size)
      store = dlcStoreOf(data, size, &later);
    f_close(f);
  }
  free(data);
  free(f);
  for (int c = 0; c < categoryCount && store >= 0; c++) {
    if ((categories[c].store == store || categories[c].secondStore == store || (categories[c].fridge && store == DLC_FRIDGE)) && (found < 0 || later))
      found = c;
  }
  return found;
}

static int kindOfOther(const char *drivePath, const FILINFO &e) {
  uint32_t key = esp_rom_crc32_le(0, (const uint8_t *)drivePath, strlen(drivePath));
  const uint32_t more[2] = {(uint32_t)e.fsize, (uint32_t)e.fdate << 16 | e.ftime};
  key = esp_rom_crc32_le(key, (const uint8_t *)more, sizeof more);
  static int next = 0;  // the folder comes in the same order each time
  for (int i = 0; i < kindsKnown; i++) {
    const int k = (next + i) % kindsKnown;
    if (otherKinds[k].key == key) {
      next = k + 1;
      return otherKinds[k].category;
    }
  }
  const int category = categoryOfFile(drivePath, (uint32_t)e.fsize);
  if (kindCount < MAX_OTHERS)
    otherKinds[kindCount++] = {key, category};
  return category;
}

static void lookThroughOthers(const char *drivePath, int depth, int *seen) {
  FF_DIR dir;
  FILINFO *e = (FILINFO *)heap_caps_malloc(sizeof(FILINFO), MALLOC_CAP_SPIRAM);
  if (!e || f_opendir(&dir, drivePath) != FR_OK) {
    free(e);
    return;
  }
  char path[BOARD_PATH_BYTES + 2];  // "0:/dlc/PS/..."
  while (otherCount < MAX_OTHERS && f_readdir(&dir, e) == FR_OK && e->fname[0]) {
    menuLoadingStep(++*seen, itemCount);
    if (e->fname[0] == '.' || strlen(drivePath) + 1 + strlen(e->fname) >= sizeof path)
      continue;
    snprintf(path, sizeof path, "%s/%s", drivePath, e->fname);
    if (e->fattrib & AM_DIR) {
      if (depth < OTHERS_DEPTH)
        lookThroughOthers(path, depth + 1, seen);
      continue;
    }
    if (!hasExtension(e->fname, ".jpg") && !hasExtension(e->fname, ".bin") && !(listsByRecord() && hasExtension(e->fname, ".txt")))
      continue;
    const int category = kindOfOther(path, *e);
    char *kept = category < 0 ? NULL : (char *)heap_caps_malloc(strlen(path + 2) + 1, MALLOC_CAP_SPIRAM);
    if (kept) {
      strcpy(kept, path + 2);
      others[otherCount++] = {kept, (int8_t)category, false};
    }
  }
  f_closedir(&dir);
  free(e);
}

static void forgetOthers() {
  for (int i = 0; i < otherCount; i++)
    free(others[i].path);
  free(others);
  others = NULL;
  otherCount = 0;
  othersLooked = false;
}

static void lookForOthers(int *seen) {
  if (othersLooked || !(SD.exists(otherFolder()) || listsByRecord()))
    return;
  othersLooked = true;
  others = (OtherItem *)heap_caps_malloc(MAX_OTHERS * sizeof *others, MALLOC_CAP_SPIRAM);
  otherKinds = (OtherKind *)heap_caps_malloc(MAX_OTHERS * sizeof *otherKinds, MALLOC_CAP_SPIRAM);
  if (others && otherKinds) {
    const uint32_t t0 = millis();
    readKinds();
    char path[16];
    if (listsByRecord()) {  // its own folder too
      snprintf(path, sizeof path, "0:%s", gameIsMix() ? "/dlc_mix" : "/dlc_meets");
      lookThroughOthers(path, 0, seen);
    }
    snprintf(path, sizeof path, "0:%s", otherFolder());
    lookThroughOthers(path, 0, seen);
    if (kindCount > kindsKnown)
      writeKinds();
    Serial.printf("[dlc] %s: %d items, %d files read, %u ms\n", otherFolder(), otherCount, kindCount - kindsKnown, (unsigned)(millis() - t0));
  }
  free(otherKinds);
  otherKinds = NULL;
}

static void otherName(const OtherItem &item, char *out) {  // NAME_CHARS
  const char *name = strrchr(item.path, '/') + 1;
  snprintf(out, NAME_CHARS, "%.*s", (int)strlen(name) - 4, name);
}

// Adds those of this category to its list. One whose name is in the list already is that item once more.
static void addOthers(int category, int *seen) {
  lookForOthers(seen);
  const int before = itemCount;
  for (int i = 0; i < otherCount; i++) {
    others[i].listed = false;
    if (others[i].category != category || itemCount >= MAX_ITEMS)
      continue;
    char name[NAME_CHARS];
    otherName(others[i], name);
    bool known = false;
    for (int k = 0; k < itemCount && !known; k++)
      known = !strcasecmp(itemNames[k], name);
    if (known)
      continue;
    strcpy(itemNames[itemCount++], name);
    others[i].listed = true;
  }
  if (itemCount > before)
    qsort(itemNames, itemCount, NAME_CHARS, compareNames);
}

// The files of one item: a pierce's parts in name order, or the one file.
static char itemPaths[DLC_MAX_PARTS][2 * NAME_CHARS + 24];
static const char *itemPathList[DLC_MAX_PARTS];

static int itemFiles(const Category &category, const char *item) {
  int count = 0;
  for (int i = 0; i < otherCount; i++) {
    char name[NAME_CHARS];
    if (!others[i].listed || others[i].category != &category - categories)
      continue;
    otherName(others[i], name);
    if (!strcasecmp(name, item)) {
      itemPathList[0] = others[i].path;
      return 1;
    }
  }
  if (category.secondStore < 0) {
    snprintf(itemPaths[0], sizeof itemPaths[0], "%s/%s%s", category.folder, item, isDeco(category) ? ".bin" : itemExtension());
    count = 1;
  } else {
    char folder[2 * NAME_CHARS + 24];
    snprintf(folder, sizeof folder, "%s/%s", category.folder, item);
    char names[DLC_MAX_PARTS][NAME_CHARS];
    File dir = SD.open(folder);
    if (dir) {
      for (File f = dir.openNextFile(); f && count < DLC_MAX_PARTS; f = dir.openNextFile()) {
        if (!f.isDirectory() && isJpeg(f.name()))
          strlcpy(names[count++], f.name(), NAME_CHARS);
        f.close();
      }
      dir.close();
    }
    qsort(names, count, NAME_CHARS, compareNames);
    for (int i = 0; i < count; i++)
      snprintf(itemPaths[i], sizeof itemPaths[i], "%s/%s", folder, names[i]);
    if (!count) {  // a loose pierce file scanItems could not move into its folder
      snprintf(itemPaths[0], sizeof itemPaths[0], "%s/%s%s", category.folder, item, itemExtension());
      if (SD.exists(itemPaths[0]))
        count = 1;
    }
  }
  for (int i = 0; i < count; i++)
    itemPathList[i] = itemPaths[i];
  return count;
}

// ---- one category ------------------------------------------------------------------------------------------------------------

static void usageText(const Category &category, char *out, size_t size) {
  if (isDeco(category))
    snprintf(out, size, "%s", dlcPierceIsPluggedIn(NULL) ? "Plugged in" : "");
  else if (category.fridge)
    snprintf(out, size, "%d/%d + %d/%d", dlcStoreUsed(DLC_FRIDGE), dlcStoreSlots(DLC_FRIDGE), dlcStoreUsed(category.store), dlcStoreSlots(category.store));
  else if (category.secondStore < 0)
    snprintf(out, size, "%d/%d", dlcStoreUsed(category.store), dlcStoreSlots(category.store));
  else
    snprintf(out, size, "%d/%d + %d/%d", dlcStoreUsed(category.store), dlcStoreSlots(category.store), dlcStoreUsed(category.secondStore), dlcStoreSlots(category.secondStore));
}

// `noteFailed`: the note says an install did not work, in the warnings' red (the owner, 5 December: it was white like "Installed").
static void drawItems(uint16_t *canvas, const Category &category, int selected, int scroll, bool installed, const char *note, bool full,
                      bool noteFailed = false) {
  UiDrawScope again([&category, selected, scroll, installed, note, full, noteFailed](uint16_t *c) {
    drawItems(c, category, selected, scroll, installed, note, full, noteFailed);
  });
  uiSetTarget(canvas);
  menuDrawPanel(canvas, full);
  menuLookTitle(category.label);
  const ItemLayout &layout = *category.layout;
  if (!itemCount && !note) {  // nothing to install: where this type's files go
    char where[NAME_CHARS + 24];
    snprintf(where, sizeof where, "Put them in %s", category.folder);
    menuLookEmpty("No items found", where, "on the microSD card.");
    menuLookHints(nullptr, false);
    return;
  }
  drawThumb(canvas, layout);
  menuLookScrollBar(layout.listTop, layout.rows * layout.rowH, layout.rows, itemCount, scroll);
  for (int r = 0; r < layout.rows && scroll + r < itemCount; r++) {
    const int i = scroll + r;
    menuLookRow(layout.listTop + r * layout.rowH, layout.rowH, i == selected, itemNames[i],
                i == selected && installed ? (isDeco(category) ? "Plugged in" : "Installed") : "");
  }
  char status[64];
  if (note) {  // what installing it came to, or that the card is being read
    menuLookFit(UI_FONT_SMALL, note, MENU_RIGHT - MENU_LEFT, status, sizeof status);
    uiText(UI_FONT_SMALL, MENU_LEFT, MENU_HELP_Y, status, noteFailed ? MENU_DANGER : MENU_TEXT);
  } else if (isDeco(category)) {  // plugged in is half of it: the game links the pierce
    menuLookHelp(!strcmp(itemNames[selected], UNLINK_ROW) ? "Then you can link another one."
                 : dlcPierceIsPluggedIn(NULL)              ? "Now choose PIERCE in the game."
                                                           : "");
  } else {
    if (category.fridge)
      snprintf(status, sizeof status, "Fridge %d/%d, restaurant %d/%d", dlcStoreUsed(DLC_FRIDGE), dlcStoreSlots(DLC_FRIDGE), dlcStoreUsed(category.store), dlcStoreSlots(category.store));
    else
      usageText(category, status, sizeof status);  // how many of this type are in the game, of how many fit: the count alone
    menuLookHelp(status);
  }
  menuLookHints(itemCount ? MENU_CHOOSE_WORD : nullptr, itemCount > 0);
}

static void runCategory(uint16_t *canvas, const Category &category) {
  itemCount = 0;
  thumbW = thumbH = 0;
  drawItems(canvas, category, 0, 0, false, "Reading the card...", true);  // a big folder takes the card a few seconds to list
  menuPushPanel(canvas, true);
  const uint32_t t0 = millis();
  static uint16_t lastCounts[32];  // each category's last count of entries: how far along the bar is
  const int index = (int)(&category - categories);
  const bool remembered = index >= 0 && index < 32;
  menuLoadingBegin(canvas, category.label, "Looking for items", "item", "items", remembered ? lastCounts[index] : 0, true);
  const bool deco = isDeco(category);
  if (deco)
    makeFolder(category.folder);  // cards from before this folder existed
  int seen = listsByRecord() ? 0 : scanItems(category.folder, category.secondStore >= 0, deco ? ".bin" : itemExtension(), !deco);
  if (!deco)
    addOthers(index, &seen);
  menuLoadingEnd();
  if (remembered)
    lastCounts[index] = (uint16_t)seen;
  Serial.printf("[dlc] %s: %d items, listed in %u ms\n", category.label, itemCount, (unsigned)(millis() - t0));
  bool unlinkRow = deco && itemCount < MAX_ITEMS && dlcPierceIsLinked();
  if (unlinkRow) {
    memmove(itemNames[1], itemNames[0], (size_t)itemCount++ * NAME_CHARS);
    strlcpy(itemNames[0], UNLINK_ROW, NAME_CHARS);
  }
  int selected = 0, scroll = 0;
  bool installed = false, pictureDue = true, full = false, redraw = true, noteFailed = false;
  const char *noteText = NULL;
  static char note[48];
  uint32_t movedAt = millis(), noteAt = 0;
  MenuKeys keys;
  menuKeysBegin(&keys);
  for (;;) {
    menuServiceSerial(canvas);
    const uint8_t pressed = menuKeysPoll(&keys);
    if (pressed & MENU_BACK)
      return;
    if (itemCount && (pressed & (MENU_DOWN | MENU_UP))) {
      moveSelection(&selected, &scroll, itemCount, category.layout->rows, pressed);
      installed = false;
      pictureDue = true;
      thumbW = 0;
      noteText = NULL;
      movedAt = millis();
      redraw = true;
    }
    if (unlinkRow && selected == 0 && (pressed & MENU_CHOOSE)) {
      dlcPierceUnlink();
      memmove(itemNames[0], itemNames[1], (size_t)--itemCount * NAME_CHARS);
      unlinkRow = false;
      strlcpy(note, "Done: the game lets go of it", sizeof note);
      noteText = note;
      noteAt = millis();
      noteFailed = installed = false;
      pictureDue = redraw = true;
      movedAt = millis();
    } else if (itemCount && (pressed & MENU_CHOOSE)) {
      const int parts = itemFiles(category, itemNames[selected]);
      if (deco && dlcPierceIsPluggedIn(itemPathList[0])) {  // B on the one that is in takes it out
        dlcPierceTakeOut();
        strlcpy(note, "Taken out", sizeof note);
        noteFailed = false;
      } else if (deco) {
        noteFailed = !dlcPiercePlugIn(itemPathList[0], note, sizeof note);
      } else {
        noteFailed = !dlcInstallFiles(itemPathList, parts, note, sizeof note);
      }
      Serial.printf("[dlc] %s: %s\n", itemNames[selected], note);
      installed = deco ? dlcPierceIsPluggedIn(itemPathList[0]) : dlcFilesInstalled(itemPathList, parts);
      noteText = note;
      noteAt = millis();
      redraw = true;
    }
    if (noteText && itemCount && millis() - noteAt > NOTE_SHOWN_MS) {
      noteText = NULL;
      redraw = true;
    }
    if (itemCount && pictureDue && !(unlinkRow && selected == 0) && millis() - movedAt > PICTURE_AFTER_MS) {
      pictureDue = false;
      const int parts = itemFiles(category, itemNames[selected]);
      if (parts)
        loadThumb(itemPathList[0]);
      installed = parts && (deco ? dlcPierceIsPluggedIn(itemPathList[0]) : dlcFilesInstalled(itemPathList, parts));
      redraw = true;
    }
    if (redraw) {
      drawItems(canvas, category, selected, scroll, installed, noteText, full, noteText && noteFailed);
      menuPushPanel(canvas, full);
      full = redraw = false;
    }
    delay(6);
  }
}

// ---- removing what is installed ------------------------------------------------------------------------------------------------
// By type, as installing is (the owner, 23 November: one list of everything in the game, up to 101 items on a 4U, in the order of the
// stores' numbers, was hard to find anything in): first the types that have something installed, in the order the first screen lists
// its categories, then that type's items by name.

struct InstalledItem {
  int8_t store, slot;
  bool fromCard;
  char name[NAME_CHARS];
};
static InstalledItem *installedItems = NULL;
static int installedCount = 0;
constexpr int MAX_INSTALLED = 110;  // the 4U's stores hold 101

static int compareInstalled(const void *a, const void *b) {
  return strcasecmp(((const InstalledItem *)a)->name, ((const InstalledItem *)b)->name);
}

// The items of one store, by name.
static void scanInstalled(int store) {
  installedCount = 0;
  for (int slot = 0; slot < dlcStoreSlots(store) && installedCount < MAX_INSTALLED; slot++) {
    if (!dlcSlotUsed(store, slot))
      continue;
    InstalledItem &item = installedItems[installedCount++];
    item.store = (int8_t)store;
    item.slot = (int8_t)slot;
    item.fromCard = dlcSlotName(store, slot, item.name, sizeof item.name);
  }
  qsort(installedItems, installedCount, sizeof(InstalledItem), compareInstalled);
}

// The stores that hold something, in the first screen's order (a category can fill two: a pierce's destination and its recipes), then
// any store no category of this game lists.
static int8_t removeTypes[DLC_STORE_COUNT];
static int removeTypeCount = 0;
static void addRemoveType(int store) {
  if (store < 0 || store >= DLC_STORE_COUNT || dlcStoreUsed(store) <= 0)
    return;
  for (int i = 0; i < removeTypeCount; i++) {
    if (removeTypes[i] == store)
      return;
  }
  removeTypes[removeTypeCount++] = (int8_t)store;
}
static void scanRemoveTypes() {
  removeTypeCount = 0;
  for (int c = 0; c < categoryCount; c++) {
    addRemoveType(categories[c].store);
    addRemoveType(categories[c].secondStore);
    if (categories[c].fridge)
      addRemoveType(DLC_FRIDGE);
  }
  for (int store = 0; store < DLC_STORE_COUNT; store++)
    addRemoveType(store);
}

static void drawRemoveTypes(uint16_t *canvas, int selected, int scroll, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawRemoveTypes(c, selected, scroll, full); });
  uiSetTarget(canvas);
  menuDrawPanel(canvas, full);
  menuLookTitle("Remove items");
  if (!removeTypeCount) {
    menuLookEmpty("Nothing installed", nullptr);
    menuLookHints(nullptr, false);
    return;
  }
  menuLookScrollBar(LIST_TOP, LIST_ROWS * ROW_H, LIST_ROWS, removeTypeCount, scroll);
  for (int r = 0; r < LIST_ROWS && scroll + r < removeTypeCount; r++) {
    const int i = scroll + r, store = removeTypes[i];
    char count[24];
    snprintf(count, sizeof count, "%d", dlcStoreUsed(store));
    menuLookRow(LIST_TOP + r * ROW_H, ROW_H, i == selected, dlcStoreName(store), count);
  }
  menuLookHints(MENU_CHOOSE_WORD);
}

static void drawInstalled(uint16_t *canvas, int store, int selected, int scroll, bool armed, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawInstalled(c, store, selected, scroll, armed, full); });
  uiSetTarget(canvas);
  menuDrawPanel(canvas, full);
  menuLookTitle(dlcStoreName(store));
  menuLookScrollBar(LIST_TOP, LIST_ROWS * ROW_H, LIST_ROWS, installedCount, scroll);
  for (int r = 0; r < LIST_ROWS && scroll + r < installedCount; r++) {
    const int i = scroll + r;
    const bool asking = i == selected && armed;  // the first press asks, in red; the second removes
    menuLookRow(LIST_TOP + r * ROW_H, ROW_H, i == selected, installedItems[i].name, asking ? "Press B again" : "", asking);
  }
  menuLookHints(MENU_CHOOSE_WORD);
}

// One type's items. Returns when the owner goes back, or when the last of them has been removed.
static void runRemoveType(uint16_t *canvas, int store) {
  scanInstalled(store);
  int selected = 0, scroll = 0;
  bool armed = false, redraw = true, full = true;
  MenuKeys keys;
  menuKeysBegin(&keys);
  while (installedCount) {
    menuServiceSerial(canvas);
    const uint8_t pressed = menuKeysPoll(&keys);
    if (pressed & MENU_BACK)
      break;
    if (pressed & (MENU_DOWN | MENU_UP)) {
      moveSelection(&selected, &scroll, installedCount, LIST_ROWS, pressed);
      armed = false;
      redraw = true;
    }
    if (pressed & MENU_CHOOSE) {
      if (!armed) {
        armed = true;  // the first press asks, the second erases
      } else {
        const InstalledItem &item = installedItems[selected];
        const bool ok = dlcRemoveSlot(item.store, item.slot);
        Serial.printf("[dlc] removed %s from %s slot %d: %s\n", item.name, dlcStoreName(item.store), item.slot, ok ? "ok" : "FAILED");
        armed = false;
        scanInstalled(store);
        if (selected >= installedCount)
          selected = max(installedCount - 1, 0);
        scroll = menuLookScroll(selected, LIST_ROWS, installedCount);
      }
      redraw = true;
    }
    if (redraw && installedCount) {
      drawInstalled(canvas, store, selected, scroll, armed, full);
      menuPushPanel(canvas, full);
      full = redraw = false;
    }
    delay(6);
  }
}

static void runRemove(uint16_t *canvas) {
  installedItems = (InstalledItem *)heap_caps_malloc(MAX_INSTALLED * sizeof(InstalledItem), MALLOC_CAP_SPIRAM);
  if (!installedItems)
    return;
  scanRemoveTypes();
  int selected = 0, scroll = 0;
  bool redraw = true, full = true;
  MenuKeys keys;
  menuKeysBegin(&keys);
  for (;;) {
    menuServiceSerial(canvas);
    const uint8_t pressed = menuKeysPoll(&keys);
    if (pressed & MENU_BACK)
      break;
    if (removeTypeCount && (pressed & (MENU_DOWN | MENU_UP))) {
      moveSelection(&selected, &scroll, removeTypeCount, LIST_ROWS, pressed);
      redraw = true;
    }
    if (removeTypeCount && (pressed & MENU_CHOOSE)) {
      runRemoveType(canvas, removeTypes[selected]);
      scanRemoveTypes();  // a type that was emptied is gone from the list
      if (selected >= removeTypeCount)
        selected = max(removeTypeCount - 1, 0);
      scroll = menuLookScroll(selected, LIST_ROWS, removeTypeCount);
      menuKeysBegin(&keys);
      redraw = full = true;
    }
    if (redraw) {
      drawRemoveTypes(canvas, selected, scroll, full);
      menuPushPanel(canvas, full);
      full = redraw = false;
    }
    delay(6);
  }
  free(installedItems);
  installedItems = NULL;
  dlcForgetNames();
}

// ---- the first screen ----------------------------------------------------------------------------------------------------------

static void drawMain(uint16_t *canvas, int selected, int scroll, bool full) {
  UiDrawScope again([=](uint16_t *c) { drawMain(c, selected, scroll, full); });
  const int rowRemove = categoryCount, mainRows = categoryCount + 1;
  uiSetTarget(canvas);
  menuDrawPanel(canvas, full);
  menuLookTitle("DLC");
  menuLookScrollBar(LIST_TOP, LIST_ROWS * ROW_H, LIST_ROWS, mainRows, scroll);
  for (int r = 0; r < LIST_ROWS && scroll + r < mainRows; r++) {
    const int i = scroll + r;
    char usage[24] = "";
    if (i != rowRemove)
      usageText(categories[i], usage, sizeof usage);
    menuLookRow(LIST_TOP + r * ROW_H, ROW_H, i == selected, i == rowRemove ? "Remove items" : categories[i].label, usage);
  }
  menuLookHints(MENU_CHOOSE_WORD);
}

bool dlcMenuRun(uint16_t *given) {
  uint16_t *canvas = given ? given : uiCanvasAlloc();
  itemNames = (char (*)[NAME_CHARS])heap_caps_malloc((size_t)MAX_ITEMS * NAME_CHARS, MALLOC_CAP_SPIRAM);
  thumb = (uint16_t *)heap_caps_malloc((size_t)THUMB_MAX_W * THUMB_MAX_H * 2, MALLOC_CAP_SPIRAM);
  const bool opened = canvas && itemNames && thumb;
  if (!opened) {
    Serial.println("[dlc] no memory for the menu");
  } else {
    audioSilence();
    Serial.println("[dlc] menu open");
    categories = gameIsMix() ? MIX_CATEGORIES : game.isMeets ? MEETS_CATEGORIES : gameIsIdl() ? IDL_CATEGORIES : gameIsId() ? ID_CATEGORIES : gameIs4U() ? FOURU_CATEGORIES : PS_CATEGORIES;
    categoryCount = gameIsMix() ? sizeof MIX_CATEGORIES / sizeof MIX_CATEGORIES[0]
                    : game.isMeets ? sizeof MEETS_CATEGORIES / sizeof MEETS_CATEGORIES[0]
                    : gameIsIdl() ? sizeof IDL_CATEGORIES / sizeof IDL_CATEGORIES[0]
                    : gameIsId() ? sizeof ID_CATEGORIES / sizeof ID_CATEGORIES[0]
                    : gameIs4U() ? sizeof FOURU_CATEGORIES / sizeof FOURU_CATEGORIES[0]
                                 : sizeof PS_CATEGORIES / sizeof PS_CATEGORIES[0];
    uiSetTarget(canvas);
    int selected = 0, scroll = 0;
    bool redraw = true, full = true;
    MenuKeys keys;
    menuKeysBegin(&keys);
    for (;;) {
      menuServiceSerial(canvas);
      const uint8_t pressed = menuKeysPoll(&keys);
      if (pressed & MENU_BACK)
        break;
      if (pressed & (MENU_DOWN | MENU_UP)) {
        moveSelection(&selected, &scroll, categoryCount + 1, LIST_ROWS, pressed);
        redraw = true;
      }
      if (pressed & MENU_CHOOSE) {
        if (selected == categoryCount)
          runRemove(canvas);
        else
          runCategory(canvas, categories[selected]);
        menuKeysBegin(&keys);
        redraw = full = true;
      }
      if (redraw) {
        drawMain(canvas, selected, scroll, full);
        menuPushPanel(canvas, full);
        full = redraw = false;
      }
      delay(6);
    }
    Serial.println("[dlc] menu closed");
  }
  forgetOthers();
  free(itemNames);
  itemNames = NULL;
  free(thumb);
  thumb = NULL;
  if (!given)
    uiCanvasFree(canvas);
  return opened;
}

// ---- opening by itself -----------------------------------------------------------------------------------------------------------

static bool romHasDownloadWait(const DownloadWait &wait) {
  for (size_t i = 0; i < sizeof wait.code; i++) {
    if (*rom_ptr(E, wait.pc - E->dev.rom_base - 16 + i) != wait.code[i])
      return false;
  }
  return true;
}

bool dlcMenuCheckDownloadScreen() {
  static int known = -1;  // does this ROM have the screen where we expect it, and the card a /dlc folder
  static uint32_t sampledAt = 0, window = 0;
  static int quiet = QUIET_SAMPLES_TO_REARM;
  if (known == 0)
    return false;
  const uint32_t ms = millis();
  if (ms - sampledAt < SAMPLE_EVERY_MS)
    return false;
  sampledAt = ms;
  const DownloadWait &wait = !strcmp(E->dev.name, "idl-15")      ? IDL_15_DOWNLOAD_WAIT
                             : !strcmp(E->dev.name, "idl-spacey")  ? IDL_SPACEY_DOWNLOAD_WAIT
                             : !strcmp(E->dev.name, "id-melody")   ? ID_MELODY_DOWNLOAD_WAIT
                             : gameIsIdl()                       ? IDL_DOWNLOAD_WAIT
                             : gameIsId()                        ? ID_DOWNLOAD_WAIT
                             : !gameIs4U()                       ? PS_DOWNLOAD_WAIT
                             : !strcmp(E->dev.name, "4u-plain")  ? FOURU_DOWNLOAD_WAIT
                                                                 : FOURU_PLUS_DOWNLOAD_WAIT;
  if (known < 0) {
    known = !gameIsMix() && dlcAvailable() && romHasDownloadWait(wait);  // the m!x: its Download screen isn't mapped (open the menu from the board's menu)
    Serial.printf("[dlc] Download screen check %s\n", known ? "on" : "off");
    if (!known)
      return false;
  }
  const bool hit = E->pc == wait.pc;
  window = ((window << 1) | (hit ? 1u : 0u)) & ((1u << WINDOW_SAMPLES) - 1);
  quiet = hit ? 0 : quiet + 1;
  static bool shut = false;  // the menu has been shown for this visit to the screen
  if (quiet >= QUIET_SAMPLES_TO_REARM)
    shut = false;
  if (shut || __builtin_popcount(window) < HITS_TO_OPEN)
    return false;
  shut = true;
  window = 0;
  Serial.println("[dlc] the game is on its Download screen");
  dlcMenuRun(NULL);
  lifecycleResume();
  return true;
}
