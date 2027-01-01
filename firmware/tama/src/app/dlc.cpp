#include "dlc.h"

#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>

#include "../core/wlog.h"
#include "app.h"
#include "game.h"
#include "meets.h"
#include "romcard.h"

constexpr size_t MAX_FILE_BYTES = 128 * 1024;
constexpr size_t MIN_RECORD_BYTES = 0x60;
constexpr int MAX_TRAILING_BYTES = 16;  // a record's end may be padded by this much when its length field is wrong
constexpr size_t NAME_OFFSET = 0x06, NAME_END = 0x34, ID_OFFSET = 0x34, LENGTH_OFFSET = 0x48;
constexpr size_t TYPE_OFFSET = 0x4E, CATEGORY_OFFSET = 0x50, FLAG_OFFSET = 0x51;
constexpr uint32_t ROM_PAGE_BYTES = 4096;
constexpr size_t MAX_NAMES_BYTES = 128 * 1024;
constexpr int NO_STORE = -1;

// The ROM of the game that runs, up to the end of the 4 KB page `at` is in. The Meets / On has a core of its own.
static const uint8_t *romAt(uint32_t at) {
  return game.isMeets ? meetsRomAt(at) : rom_ptr(E, at);
}
static uint8_t *romToWrite(uint32_t at) {
  return game.isMeets ? meetsRomToWrite(at) : rom_wptr(E, at);
}

struct Store {
  const char *name;
  uint32_t base, slotBytes;
  int slots;
};
// A store this game doesn't have has no slots.
static const Store PS_STORES[DLC_STORE_COUNT] = {
    {"Meals", 0x5A0000, 0x0800, 20},       {"Snacks", 0x5B0000, 0x0800, 15},      {"Clothing", 0x610000, 0x4000, 5},
    {"Accessories", 0x660000, 0x2000, 10}, {"Items", 0x6B0000, 0x2000, 10},       {"Wallpapers", 0x6F0000, 0x2000, 10},
    {"Games", 0x710000, 0x8000, 2},        {"Destinations", 0x720000, 0x8000, 2}, {"Recipes", 0x750000, 0x8000, 4},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"Stamp Cards", 0x740000, 0x8000, 1},
};
static const Store IDL_STORES[DLC_STORE_COUNT] = {
    {"Meals", 0x590000, 0x0800, 20},       {"Snacks", 0x5A0000, 0x0800, 20},      {"Clothing", 0x600000, 0x4000, 5},
    {"Accessories", 0x650000, 0x2000, 10}, {"Items", 0x6A0000, 0x2000, 10},       {"Wallpapers", 0x780000, 0x2000, 10},
    {"Games", 0x7A0000, 0x8000, 2},        {"Destinations", 0x7B0000, 0x8000, 2}, {"", 0, 0, 0},
    {"Daily Items", 0x740000, 0x8000, 5},  {"Letters", 0x7C0000, 0x0800, 20},     {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
};
static const Store ID_STORES[DLC_STORE_COUNT] = {
    {"Meals", 0x3C0000, 0x0800, 6},        {"Snacks", 0x3C3800, 0x0800, 3},       {"Outfits", 0x380000, 0x2000, 5},
    {"Accessories", 0x3B0000, 0x2000, 3},  {"Toys", 0x370000, 0x1800, 4},         {"Interior", 0x390000, 0x2000, 4},
    {"Games", 0x360000, 0x8000, 2},        {"Destinations", 0x0E0000, 0x8000, 2}, {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"Letters", 0x3A0000, 0x0800, 10},     {"Backdrops", 0x38E000, 0x2000, 1},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
};
static const Store FOURU_STORES[DLC_STORE_COUNT] = {  // the firmware's own geometry; TamaDepa's 15 slots run on into a store nothing is routed to
    {"Meals", 0x5B0000, 0x0800, 20},       {"Snacks", 0x5C0000, 0x0800, 20},      {"Clothes", 0x610000, 0x4000, 5},
    {"Accessories", 0x660000, 0x2000, 10}, {"TamaDepa", 0x6C0000, 0x2000, 15},    {"Interior", 0x6F0000, 0x2000, 10},
    {"Game Center", 0x710000, 0x8000, 2},  {"Door Icon", 0x720000, 0x8000, 4},    {"", 0, 0, 0},
    {"", 0, 0, 0},                         {"", 0, 0, 0},                         {"", 0, 0, 0},
    {"Decorations", 0x5A0000, 0x2000, 4},  {"Coupon", 0x740000, 0x2000, 1},       {"Bingo", 0x750000, 0x8000, 1},
    {"Gashapon", 0x760000, 0x8000, 1},     {"Characters", 0x780000, 0x8000, 8},  {"", 0, 0, 0},
};

// The m!x, the Meets, the On and the Some (found 2026-12-31 on the PC cores) are one family here. What is downloaded lies in stores that the
// game's own shops read: it is on sale there, before the shop's own things and with a pink heart, for as long as its record is in the store; a
// game is in the shop's game corner, a trip at the end of the travel list. One table in the ROM says where the stores are, the same table in
// every version but for its place and a few numbers, so it is read from the ROM. Food marked for the home (nearly all of the Meets / On's) is
// sold nowhere: it goes in the fridge, as a present does. That is one of the items the game owns: 2 bits an item in its memory, how many there
// are, and a place in the flash for each item's record. Foods are the items 0-21, of which 0 and 1 are the ones every game starts with.
constexpr uint32_t FRIDGE_BASE = 0x631000;
constexpr int FRIDGE_FIRST_ITEM = 2, FRIDGE_SLOTS = 20;
static bool gameHasShops() {
  return gameIsMix() || game.isMeets;
}
static bool ownedItemsKnown();

static const Store *shopStores() {
  static const struct {
    int8_t store;  // -1: nothing that goes round is for it
    const char *name;
  } ROWS[] = {{DLC_MEALS, "Restaurant Meals"}, {DLC_SNACKS, "Restaurant Snacks"}, {-1, ""}, {DLC_ACCESSORIES, "Accessories"}, {DLC_ITEMS, "Items"}, {-1, ""},
              {DLC_WALLPAPERS, "Rooms"},       {DLC_GAMES, "Games"},              {DLC_DESTINATIONS, "Destinations"}};
  constexpr int ROW_COUNT = sizeof ROWS / sizeof ROWS[0], ROW_BYTES = 16;  // a row: a slot's bytes (32 bits), the store's 64 KB block (from 1), its slots
  static const uint8_t FIRST_ROW[6] = {0x00, 0x08, 0x00, 0x00, 0x62, 20};
  static Store stores[DLC_STORE_COUNT];
  static uint32_t readFor = 0;
  if (readFor == game.hash)
    return stores;
  readFor = game.hash;
  memset(stores, 0, sizeof stores);
  uint8_t table[ROW_COUNT * ROW_BYTES];
  uint32_t found = 0;
  for (uint32_t at = 0x180000; at < 0x1F0000 && !found; at += 4) {
    if (*romAt(at) != FIRST_ROW[0] || *romAt(at + 1) != FIRST_ROW[1])
      continue;
    for (size_t i = 0; i < sizeof table; i++)
      table[i] = *romAt(at + i);
    bool sound = !memcmp(table, FIRST_ROW, sizeof FIRST_ROW);
    for (int r = 0; r < ROW_COUNT && sound; r++) {
      const uint8_t *row = table + r * ROW_BYTES;
      sound = row[3] == 0 && (row[1] || row[2]) && row[4] >= 0x62 && row[4] <= 0x90 && row[5] >= 1 && row[5] <= 20;
    }
    if (sound)
      found = at;
  }
  for (int r = 0; r < ROW_COUNT && found; r++) {
    const uint8_t *row = table + r * ROW_BYTES;
    if (ROWS[r].store >= 0)
      stores[ROWS[r].store] = {ROWS[r].name, (uint32_t)(row[4] - 1) << 16, row[0] | (uint32_t)row[1] << 8 | (uint32_t)row[2] << 16, row[5]};
  }
  if (found && ownedItemsKnown())
    stores[DLC_FRIDGE] = {"Fridge", FRIDGE_BASE, 0x0800, FRIDGE_SLOTS};
  Serial.printf("[dlc] shops: %s 0x%x, fridge %s\n", found ? "table at" : "table not found", (unsigned)found, stores[DLC_FRIDGE].slots ? "known" : "not known");
  return stores;
}

static const Store *storesOfGame() {
  return gameHasShops() ? shopStores() : gameIsIdl() ? IDL_STORES : gameIsId() ? ID_STORES : gameIs4U() ? FOURU_STORES : PS_STORES;
}
#define STORES storesOfGame()

static const char *cardFolder() {
  return gameIsMix() ? "/dlc_mix" : game.isMeets ? "/dlc_meets" : gameIsIdl() ? "/dlc_idl" : gameIsId() ? "/dlc_id" : gameIs4U() ? "/dlc_4u" : "/dlc";
}

static const char *namesPath() {
  static char path[24];
  snprintf(path, sizeof path, "%s/names.txt", cardFolder());
  return path;
}

static bool runningFromCard() {
  return (gameIsPs() || gameIsIdl() || gameIsId() || gameIs4U() || gameHasShops()) && strcmp(game.path, FLASH_ROM_PATH) != 0;
}

bool dlcAvailable() {
  return runningFromCard() && SD.exists(cardFolder());
}

const char *dlcStoreName(int store) {
  return STORES[store].name;
}
int dlcStoreSlots(int store) {
  return STORES[store].slots;
}

static uint32_t slotOffset(const Store &store, int slot) {
  return store.base + (uint32_t)slot * store.slotBytes;
}

static bool inFridge(int slot);
static bool stampCardOwned();
bool dlcSlotUsed(int store, int slot) {
  if (gameIsPs() && store == DLC_STAMPS && !stampCardOwned())
    return false;  // one the game has thrown away: only its record is still there
  if (store == DLC_FRIDGE)
    return inFridge(slot);  // also the game's own (a present, say); of one that was eaten the record is still there
  return !memcmp(romAt(slotOffset(STORES[store], slot)), "TAMAGO", 6);
}

int dlcStoreUsed(int store) {
  int used = 0;
  for (int slot = 0; slot < STORES[store].slots; slot++)
    used += dlcSlotUsed(store, slot);
  return used;
}

// Records end with a big-endian 16-bit sum of the bytes before it.
static bool checksumOk(const uint8_t *record, size_t length) {
  if (length < 3)
    return false;
  uint32_t sum = 0;
  for (size_t i = 0; i < length - 2; i++)
    sum += record[i];
  return (sum & 0xFFFF) == (uint32_t)((record[length - 2] << 8) | record[length - 1]);
}

static size_t declaredLength(const uint8_t *record, size_t available) {
  if (available < LENGTH_OFFSET + 4)
    return 0;
  const uint8_t *l = record + LENGTH_OFFSET;
  const size_t length = ((size_t)l[0] << 24) | ((size_t)l[1] << 16) | ((size_t)l[2] << 8) | l[3];
  return length >= MIN_RECORD_BYTES && length <= available ? length : 0;
}

// A P's stamp card holds its three stamps, each a record of its own. In most of the cards that go round the name was put into English and
// the card's own sum left as it was: the game never minds, so there the sums of the three stamps decide.
constexpr int STAMPS_ON_CARD = 3;
static bool stampCardOk(const uint8_t *record, size_t length) {
  if (record[TYPE_OFFSET] != 0x81 || record[CATEGORY_OFFSET] != 0x52 || record[FLAG_OFFSET] != 0x03)
    return false;
  const uint8_t *from = record + MIN_RECORD_BYTES, *end = record + length;
  for (int i = 0; i < STAMPS_ON_CARD; i++) {
    from = (const uint8_t *)memmem(from, (size_t)(end - from), "TAMAGO", 6);
    const size_t stamp = from ? declaredLength(from, (size_t)(end - from)) : 0;
    if (!stamp || !checksumOk(from, stamp))
      return false;
    from += stamp;
  }
  return true;
}

// Where the record starts in the file, and how long it is. NULL when there is no intact record.
static const uint8_t *findRecord(const uint8_t *file, size_t size, size_t *lengthOut) {
  const uint8_t *from = file;
  if (size < 6 || memcmp(file, "TAMAGO", 6)) {
    static const uint8_t END_OF_IMAGE[2] = {0xFF, 0xD9};
    const uint8_t *end = (const uint8_t *)memmem(file, size, END_OF_IMAGE, 2);
    if (end)
      from = end + 2;
    from = (const uint8_t *)memmem(from, size - (size_t)(from - file), "TAMAGO", 6);
    if (!from)
      return NULL;
  }
  const size_t available = size - (size_t)(from - file);
  const size_t declared = declaredLength(from, available);
  if (declared && (checksumOk(from, declared) || stampCardOk(from, declared))) {
    *lengthOut = declared;
    return from;
  }
  for (int trailing = 0; trailing <= MAX_TRAILING_BYTES && (size_t)trailing < available; trailing++) {
    const size_t length = available - trailing;
    if (length >= MIN_RECORD_BYTES && length >= declared && checksumOk(from, length)) {
      *lengthOut = length;
      return from;
    }
  }
  return NULL;
}

static int idlStoreFor(const uint8_t *record, const char **refusal) {
  static const struct {
    uint8_t type, category, flag;
    int8_t store;
  } ROUTES[] = {
      {0x81, 0x02, 0x01, DLC_MEALS},      {0x81, 0x0C, 0x02, DLC_SNACKS},      {0x81, 0x0D, 0x02, DLC_SNACKS},      {0x81, 0x1F, 0x00, DLC_WALLPAPERS},
      {0x81, 0x29, 0x00, DLC_DAILY_ITEMS}, {0x81, 0x29, 0x02, DLC_DAILY_ITEMS}, {0x81, 0x2A, 0x01, DLC_ITEMS},       {0x81, 0x33, 0x00, DLC_CLOTHING},
      {0x81, 0x34, 0x00, DLC_ACCESSORIES}, {0x81, 0x35, 0x00, DLC_ACCESSORIES}, {0x94, 0x47, 0x02, DLC_DESTINATIONS}, {0x94, 0x5B, 0x01, DLC_GAMES},
      {0x81, 0x51, 0x01, DLC_LETTERS},
  };
  *refusal = "Not an iD L download";  // also the 15th and Princess Spacey: their records and stores are the same
  for (const auto &route : ROUTES) {
    if (route.type == record[TYPE_OFFSET] && route.category == record[CATEGORY_OFFSET] && route.flag == record[FLAG_OFFSET])
      return route.store;
  }
  if (record[TYPE_OFFSET] == 0x81 && record[CATEGORY_OFFSET] == 0x52)
    *refusal = "Happy Mail can't be installed yet";
  return NO_STORE;
}

// The iD keys on the byte before the others' category, and its games and outings share a header: byte 0x64 tells them apart.
static int idStoreFor(const uint8_t *record, size_t length, const char **refusal) {
  static const struct {
    uint8_t type, category, flag;
    int8_t store;
  } ROUTES[] = {
      {0x01, 0x01, 0x01, DLC_MEALS},      {0x01, 0x01, 0x03, DLC_SNACKS},      {0x01, 0x04, 0x01, DLC_ITEMS},    {0x01, 0x06, 0x00, DLC_LETTERS},
      {0x01, 0x07, 0x00, DLC_WALLPAPERS}, {0x01, 0x02, 0x00, DLC_ACCESSORIES}, {0x02, 0x03, 0x01, DLC_CLOTHING}, {0x02, 0x03, 0x02, DLC_BACKDROPS},
  };
  const int type = record[TYPE_OFFSET], category = record[TYPE_OFFSET + 1], flag = record[FLAG_OFFSET];
  *refusal = "Not iD DLC";
  if (type == 0x14 && category == 0x02 && flag == 0x00)
    return length <= 0x64 ? NO_STORE : record[0x64] == 0x37 ? DLC_GAMES : DLC_DESTINATIONS;
  if (type == 0x01 && category == 0x01 && flag == 0x02)
    *refusal = "Doughnuts have no known store";
  for (const auto &route : ROUTES) {
    if (route.type == type && route.category == category && route.flag == flag)
      return route.store;
  }
  return NO_STORE;
}

// The first run of two or more digits in the record's id ("t4u_rec01301_1"): one digit would be the 4 of "t4u".
static int fourUItemId(const uint8_t *record) {
  for (size_t i = ID_OFFSET; i + 1 < LENGTH_OFFSET && record[i]; i++) {
    if (isdigit(record[i]) && isdigit(record[i + 1])) {
      int number = 0;
      for (; i < LENGTH_OFFSET && isdigit(record[i]); i++) {
        number = number * 10 + (record[i] - '0');
        if (number > 0xFFFF)
          return -1;
      }
      return number;
    }
  }
  return -1;
}

// Toys, coupons and decorations share a header, as bingo and gashapon do: the firmware tells them apart by the id's number.
static int fourUStoreFor(const uint8_t *record, const char **refusal) {
  static const struct {
    uint8_t type, category, flag;
    int8_t store;
  } ROUTES[] = {
      {0x81, 0x01, 0x01, DLC_MEALS},      {0x81, 0x02, 0x01, DLC_MEALS},        {0x81, 0x01, 0x02, DLC_SNACKS},       {0x81, 0x0D, 0x02, DLC_SNACKS},
      {0x81, 0x1F, 0x00, DLC_WALLPAPERS}, {0x81, 0x33, 0x00, DLC_CLOTHING},     {0x81, 0x34, 0x00, DLC_ACCESSORIES},  {0x81, 0x35, 0x00, DLC_ACCESSORIES},
      {0x94, 0x5B, 0x01, DLC_GAMES},      {0x94, 0x5B, 0x02, DLC_DESTINATIONS}, {0x94, 0x47, 0x02, DLC_DESTINATIONS}, {0x94, 0x48, 0x03, DLC_CHARACTERS},
  };
  const int type = record[TYPE_OFFSET], category = record[CATEGORY_OFFSET], flag = record[FLAG_OFFSET];
  const int id = fourUItemId(record), within = id < 0 ? -1 : id % 1000;
  *refusal = "Not 4U DLC";
  if (type == 0x81 && category == 0x2A && flag == 0x01) {
    if (id < 0)
      return NO_STORE;
    return within >= 601 && within <= 749 ? DLC_COUPONS : within >= 801 && within <= 949 ? DLC_DECORATIONS : DLC_ITEMS;
  }
  if (type == 0x81 && category == 0x29 && flag == 0x00)
    return within >= 301 && within <= 449 ? DLC_BINGO : within >= 601 && within <= 749 ? DLC_GASHAPON : NO_STORE;
  for (const auto &route : ROUTES) {
    if (route.type == type && route.category == category && route.flag == flag)
      return route.store;
  }
  return NO_STORE;
}

// Where the m!x keeps its owned-item states: the firmware's state reader (Dream 0x2009070) is the same code in every m!x but for the
// address it loads ("ext; ld.w %r5,imm" in the middle). The states start 3 bytes past that address. 0 when the code isn't there.
static uint32_t mixOwnedStates() {
  static const uint8_t BEFORE[] = {0xb6, 0x69, 0x0f, 0x11, 0x04, 0x6c, 0x64, 0x2e, 0x24, 0x88};
  static const uint8_t AFTER[] = {0x54, 0x22, 0x03, 0xc0, 0x45, 0x24, 0x64, 0x2e, 0x34, 0x70, 0x14, 0x8c, 0x45, 0x91, 0x54, 0x2e, 0x34, 0x70};
  static uint32_t cachedFor = 0, cached = 0;
  if (cachedFor == game.hash)
    return cached;
  cachedFor = game.hash;
  cached = 0;
  for (uint32_t at = 0x8000; at < 0x20000 && !cached; at += 2) {
    bool same = true;
    for (size_t i = 0; i < sizeof BEFORE && same; i++)
      same = *romAt(at + i) == BEFORE[i];
    for (size_t i = 0; i < sizeof AFTER && same; i++)
      same = *romAt(at + sizeof BEFORE + 4 + i) == AFTER[i];
    if (!same)
      continue;
    const uint32_t ext = *romAt(at + 10) | (uint32_t)*romAt(at + 11) << 8, ld = *romAt(at + 12) | (uint32_t)*romAt(at + 13) << 8;
    const uint32_t address = ((ext & 0x1FFF) << 6 | ((ld >> 4) & 0x3F)) + 3;
    if ((ext >> 13) == 6 && address + 0x5C / 4 < E->dev.a0ram_size)
      cached = address;
  }
  Serial.printf("[dlc] m!x owned states %s 0x%x\n", cached ? "at" : "not found, was looking for them for", (unsigned)cached);
  return cached;
}

// The same in the Meets, the On and the Some, one routine in all of them: its code loads the address the states start 0x53 bytes past.
static uint32_t meetsOwnedStates() {
  static const uint8_t BEFORE[] = {0x5b, 0x2b, 0x0b, 0xd8, 0x99, 0x08};  // cmp r3,#0x5b; bhi; lsrs r1,r3,#2; then ldr r2,[pc,#n * 4]
  static const uint8_t AFTER[] = {0x4a, 0x52, 0x18, 0x53, 0x32, 0x10, 0x78, 0x5b, 0x00, 0x06, 0x22, 0x13, 0x40, 0x18, 0x41, 0x03, 0x00, 0x03, 0x20, 0x18, 0x40, 0x70, 0x47};
  static uint32_t cachedFor = 0, cached = 0;
  if (cachedFor == game.hash)
    return cached;
  cachedFor = game.hash;
  cached = 0;
  for (uint32_t at = 0x100000; at < 0x1A0000 && !cached; at += 2) {
    bool same = true;
    for (size_t i = 0; i < sizeof BEFORE && same; i++)
      same = *romAt(at + i) == BEFORE[i];
    for (size_t i = 0; i < sizeof AFTER && same; i++)
      same = *romAt(at + sizeof BEFORE + 1 + i) == AFTER[i];
    if (!same)
      continue;
    const uint32_t loadAt = at + sizeof BEFORE, literal = ((loadAt + 4) & ~3u) + *romAt(loadAt) * 4u;
    uint32_t base = 0;
    for (int i = 3; i >= 0; i--)
      base = base << 8 | *romAt(literal + i);
    if (meetsRamAt(base + 0x53) && meetsRamAt(base + 0x53 + 0x5C / 4))
      cached = base + 0x53;
  }
  Serial.printf("[dlc] owned states at 0x%x\n", (unsigned)cached);
  return cached;
}

static bool ownedItemsKnown() {
  return (gameIsMix() ? mixOwnedStates() : meetsOwnedStates()) != 0;
}
static uint8_t *ownedByte(int item) {
  return gameIsMix() ? &E->a0ram[mixOwnedStates() + (uint32_t)item / 4] : meetsRamAt(meetsOwnedStates() + (uint32_t)item / 4);
}

constexpr int FRIDGE_MOST = 3;  // of one food: the game stops there too
static int countInFridge(int slot) {
  const int item = FRIDGE_FIRST_ITEM + slot;
  return ownedItemsKnown() ? *ownedByte(item) >> ((item & 3) * 2) & 3 : 0;
}
static bool inFridge(int slot) {
  return countInFridge(slot) != 0;
}
static void setInFridge(int slot, int count) {
  const int item = FRIDGE_FIRST_ITEM + slot, shift = (item & 3) * 2;
  uint8_t *b = ownedByte(item);
  if (!game.isMeets)
    wlog_write(E, b, 1);
  *b = (uint8_t)((*b & ~(3 << shift)) | count << shift);
}

// The P's stamp card (found 2026-12-31 on the PC core). There is one place for it, and it shows in the treasure chest only when the game's
// list of what it owns (2 bits an item, as in the m!x) has it as item 0x51. A new card starts empty: the stamps so far are a count, a
// page number and two entries that name the friends. The game does the same when a card is downloaded. Both routines have to be in this
// ROM, addresses and all: the second firmware version was not at hand, so its places are looked for.
constexpr uint32_t STAMP_STATE = 0x12DC + 3 + 0x51 / 4, STAMP_COUNT = 0x13C9, STAMP_FRIENDS = 0xEFC + 0x35 * 15, STAMP_FRIEND_BYTES = 15;
constexpr int STAMP_STATE_SHIFT = (0x51 & 3) * 2, STAMP_NEW = 3;

static bool romHas(uint32_t from, uint32_t to, uint32_t usual, const uint8_t *code, size_t size) {
  const auto at = [code, size](uint32_t place) {
    for (size_t i = 0; i < size; i++) {
      if (*romAt(place + i) != code[i])
        return false;
    }
    return true;
  };
  if (at(usual))
    return true;
  for (uint32_t place = from; place < to; place += 2) {
    if (at(place))
      return true;
  }
  return false;
}

static bool stampCardKnown() {
  static const uint8_t READ_STATE[] = {0x01, 0xc0, 0xf6, 0x69, 0x0f, 0x11, 0x04, 0x6c, 0x64, 0x2e, 0x24, 0x88, 0x4b, 0xc0, 0xc5, 0x6d, 0x54,
                                       0x22, 0x03, 0xc0, 0x45, 0x24, 0x64, 0x2e, 0x34, 0x70, 0x14, 0x8c, 0x45, 0x91, 0x54, 0x2e, 0x34, 0x70};
  static const uint8_t EMPTY_CARD[] = {
      0x00, 0xc0, 0x57, 0x6f, 0x3b, 0xc0, 0xc9, 0x6f, 0x08, 0x6c, 0x3b, 0xc0, 0xdd, 0x6f, 0x3b, 0xc0, 0xec, 0x6f, 0x00, 0xc0, 0x6b, 0x6f,
      0x74, 0x2e, 0x44, 0x8c, 0x74, 0x26, 0x94, 0x22, 0x48, 0x34, 0x05, 0x6c, 0x74, 0x2e, 0x44, 0x8c, 0x74, 0x26, 0x46, 0x2e, 0x96, 0x22,
      0x64, 0x2e, 0x54, 0x22, 0x04, 0xc0, 0x48, 0x34, 0x54, 0x2e, 0x14, 0x60, 0x45, 0xa5, 0x45, 0x68, 0xf9, 0x17, 0x64, 0x2e, 0x74, 0x2e,
      0x44, 0x8c, 0x74, 0x26, 0x45, 0x2e, 0xd5, 0x22, 0x58, 0x34, 0xc4, 0x22, 0x48, 0x34, 0x74, 0x2e, 0x14, 0x60, 0x47, 0xa5, 0xb7, 0x2a,
      0xe0, 0x17, 0x74, 0x2e, 0x04, 0x6c, 0x4f, 0xc0, 0x95, 0x6c, 0x54, 0x34, 0x4f, 0xc0, 0xa5, 0x6c, 0x54, 0x34, 0x40, 0x06};
  static uint32_t knownFor = 0;
  static bool known = false;
  if (knownFor != game.hash) {
    knownFor = game.hash;
    known = romHas(0x400000, 0x410000, 0x407762, READ_STATE, sizeof READ_STATE) && romHas(0x500000, 0x530000, 0x514F62, EMPTY_CARD, sizeof EMPTY_CARD);
    Serial.printf("[dlc] P's stamp cards: %s\n", known ? "known" : "this ROM keeps them somewhere else");
  }
  return known;
}

static bool stampCardOwned() {
  return stampCardKnown() && (E->a0ram[STAMP_STATE] >> STAMP_STATE_SHIFT & 3) != 0;
}

static void putRam(uint32_t at, uint8_t value) {
  wlog_write(E, &E->a0ram[at], 1);
  E->a0ram[at] = value;
}

static void setStampCard(int state) {  // STAMP_NEW, or 0 when it is taken away; its stamps go either way
  putRam(STAMP_STATE, (uint8_t)((E->a0ram[STAMP_STATE] & ~(3 << STAMP_STATE_SHIFT)) | state << STAMP_STATE_SHIFT));
  putRam(STAMP_COUNT, 0);
  putRam(STAMP_COUNT + 1, 0);
  for (uint32_t friendAt = STAMP_FRIENDS; friendAt < STAMP_FRIENDS + 2 * STAMP_FRIEND_BYTES; friendAt += STAMP_FRIEND_BYTES) {
    for (int i = 0; i <= 8; i++) {
      if (i != 3)
        putRam(friendAt + i, 0);
    }
  }
}

// m!x, Meets, On and Some: the second byte of the type says what it is, for food the next one where it is eaten.
static int shopStoreFor(const uint8_t *record, const char **refusal) {
  const int type = record[TYPE_OFFSET], kind = record[TYPE_OFFSET + 1], place = record[CATEGORY_OFFSET], flag = record[FLAG_OFFSET];
  int store = NO_STORE;
  if (type == 0x94 && kind == 0x02) {
    store = flag == 0x01 ? DLC_GAMES : flag == 0x02 ? DLC_DESTINATIONS : NO_STORE;
  } else if (type == 0x81) {
    switch (kind) {
      case 0x01:
        store = place == 0x01 ? DLC_FRIDGE : place == 0x02 && flag == 0x01 ? DLC_MEALS : place == 0x0D && flag == 0x02 ? DLC_SNACKS : NO_STORE;
        break;
      case 0x02:
        store = DLC_ACCESSORIES;
        break;
      case 0x04:
        store = flag == 0x01 ? DLC_ITEMS : NO_STORE;
        break;
      case 0x07:
        store = DLC_WALLPAPERS;
        break;
      case 0x08:
        store = DLC_DESTINATIONS;
        break;
    }
  }
  *refusal = gameIsMix() ? "Not m!x DLC" : "Not Meets or On DLC";
  if (store != NO_STORE && !STORES[store].slots) {
    *refusal = "This version is not known";
    return NO_STORE;
  }
  return store;
}

// The model a download was made for: 16 bits of its header. The iD L and the P's share their format, so foods, toys and pictures work on
// both. A program (a game, a place) does not: it calls its own firmware's routines by address, and on another model it stopped the game
// (24 December: all 36 of the iD L's games on a P's). Games made over for the P's by hand still have the iD L's number, so between those two
// models the calls decide. Seen from the program, the iD L's routines for downloads lie from 0x400100 on, the P's from 0x400C00. An iD L
// program may call further up as well (borrowing race, how many dango), a P's program never calls below 0x400C00: one call there makes it
// the iD L's. A program that calls neither runs on both. What the 4U takes was all made for it: its texts have two bytes for each letter. The
// m!x, the Meets and the On take each other's things, but not each other's programs.
constexpr size_t MODEL_OFFSET = 0x4C;
constexpr unsigned MODEL_IDL = 0x2DC0, MODEL_PS = 0x8DC0, MODEL_4U = 0x0101, MODEL_MIX = 0x0201, MODEL_MEETS = 0x0301;
constexpr uint8_t TYPE_PROGRAM = 0x94;

// Whose routines a program calls: MODEL_IDL, MODEL_PS, or 0 for neither.
static unsigned routinesCalled(const uint8_t *record, size_t length) {
  const auto wordAt = [record](size_t at) { return (unsigned)(record[at] | record[at + 1] << 8); };
  unsigned maker = record[CATEGORY_OFFSET] == 0x5B && record[FLAG_OFFSET] == 0x02 ? MODEL_PS : 0;  // a Deco Pierce: the P's alone has one
  for (size_t at = MIN_RECORD_BYTES; at + 6 <= length; at += 2) {
    const unsigned high = wordAt(at), low = wordAt(at + 2), call = wordAt(at + 4);
    if (high >> 13 != 6 || low >> 13 != 6 || call >> 9 != 0x0E)  // ext, ext, call: a call to anywhere
      continue;
    const uint32_t to = (uint32_t)(at + 4) + ((high >> 3 & 0x3FF) << 22 | (low & 0x1FFF) << 9 | (call & 0xFF) << 1);
    if (to >= 0x400100 && to < 0x400C00)
      return MODEL_IDL;
    if (to >= 0x400C00 && to < 0x402000)
      maker = MODEL_PS;
  }
  return maker;
}

static const char *forModel(unsigned model) {
  switch (model) {
    case MODEL_IDL:
      return "This is for the iD L";
    case MODEL_PS:
      return "This is for the P's";
    case MODEL_4U:
      return "This is for the 4U";
    case MODEL_MIX:
      return "This is for the m!x";
    case MODEL_MEETS:
      return "This is for the Meets and On";
  }
  return NULL;
}

// NULL when it is for this game, or its model is not known.
static const char *madeForAnother(const uint8_t *record, size_t length) {
  const unsigned model = record[MODEL_OFFSET] << 8 | record[MODEL_OFFSET + 1];
  const bool program = record[TYPE_OFFSET] == TYPE_PROGRAM, twoByteText = model == MODEL_4U || model == MODEL_MIX || model == MODEL_MEETS;
  if (gameIsPs() || gameIsIdl()) {
    if (twoByteText)
      return forModel(model);
    if (gameIsIdl() && model == MODEL_PS && record[TYPE_OFFSET] == 0x81 && record[CATEGORY_OFFSET] == 0x29)
      return "This is for the P's";  // a recipe or a part of a VDP pierce: the iD L's seeds have the same numbers
    if (program && (model == MODEL_IDL || model == MODEL_PS)) {
      const unsigned maker = routinesCalled(record, length);
      if (maker && (maker == MODEL_IDL) != gameIsIdl())
        return maker == MODEL_IDL ? "This is for the iD L" : "This is for the P's";
    }
  } else if (gameIs4U() && model != MODEL_4U) {
    return forModel(model);
  } else if (gameHasShops()) {
    if (model != MODEL_MIX && model != MODEL_MEETS)
      return forModel(model);
    if ((program || record[TYPE_OFFSET + 1] == 0x08) && (model == MODEL_MIX) != gameIsMix())
      return forModel(model);
  }
  return NULL;
}

// Which store a record belongs in. *refusal says why when there is none.
static int storeFor(const uint8_t *record, size_t length, const char **refusal) {
  if (const char *other = madeForAnother(record, length)) {
    *refusal = other;
    return NO_STORE;
  }
  if (gameHasShops())
    return shopStoreFor(record, refusal);
  if (gameIsIdl())
    return idlStoreFor(record, refusal);
  if (gameIsId())
    return idStoreFor(record, length, refusal);
  if (gameIs4U())
    return fourUStoreFor(record, refusal);
  const int type = record[TYPE_OFFSET], category = record[CATEGORY_OFFSET], flag = record[FLAG_OFFSET];
  *refusal = "Not P's DLC";
  if (type == 0x94) {
    if (category == 0x5B)
      return flag == 0x01 ? DLC_GAMES : DLC_DESTINATIONS;
    return category == 0x47 ? DLC_DESTINATIONS : NO_STORE;
  }
  if (type != 0x81)
    return NO_STORE;
  switch (category) {
    case 0x02:
      return DLC_MEALS;
    case 0x0D:
      return DLC_SNACKS;
    case 0x33:
      return DLC_CLOTHING;
    case 0x34:
    case 0x35:
      return DLC_ACCESSORIES;
    case 0x2A:
      return DLC_ITEMS;
    case 0x1F:
      return DLC_WALLPAPERS;
    case 0x29:
      return DLC_RECIPES;  // Connection Play recipes and the parts of a VDP pierce share these
    case 0x52:
      return flag == 0x03 ? DLC_STAMPS : NO_STORE;
  }
  return NO_STORE;
}

static bool slotHolds(const Store &store, int slot, const uint8_t *record, size_t length) {
  const uint32_t at = slotOffset(store, slot);
  for (size_t i = 0; i < length; i++) {
    if (*romAt(at + i) != record[i])
      return false;
  }
  return true;
}

static bool slotErased(const Store &store, int slot, size_t length) {
  const uint32_t at = slotOffset(store, slot);
  for (size_t i = 0; i < length; i++) {
    if (*romAt(at + i) != 0xFF)
      return false;
  }
  return true;
}

static bool recordInStore(int store, const uint8_t *record, size_t length) {
  for (int slot = 0; slot < STORES[store].slots; slot++) {
    if (slotHolds(STORES[store], slot, record, length) && (store != DLC_FRIDGE || inFridge(slot)))
      return true;
  }
  return false;
}

// Page by page: each page written has to be marked for saving.
static bool writeToRom(uint32_t at, const uint8_t *data, size_t length, bool erase) {
  while (length) {
    const size_t chunk = min<size_t>(length, ROM_PAGE_BYTES - (at % ROM_PAGE_BYTES));
    if (erase) {  // nothing there: a page the game never wrote takes no memory, and stays that way
      const uint8_t *there = romAt(at);
      size_t blank = 0;
      while (blank < chunk && there[blank] == 0xFF)
        blank++;
      if (blank == chunk) {
        at += chunk;
        length -= chunk;
        continue;
      }
    }
    uint8_t *target = romToWrite(at);
    if (!target)
      return false;
    if (erase) {
      memset(target, 0xFF, chunk);
    } else {
      memcpy(target, data, chunk);
      data += chunk;
    }
    at += chunk;
    length -= chunk;
  }
  return true;
}

static uint8_t *readWholeFile(const char *path, size_t *sizeOut) {
  File f = SD.open(path, FILE_READ);
  if (!f)
    return NULL;
  const size_t size = f.size();
  uint8_t *data = size && size <= MAX_FILE_BYTES ? (uint8_t *)heap_caps_malloc(size + 1, MALLOC_CAP_SPIRAM) : NULL;
  if (data && f.read(data, size) != size) {
    free(data);
    data = NULL;
  }
  f.close();
  if (data) {
    data[size] = 0;
    *sizeOut = size;
  }
  return data;
}

struct Part {
  uint8_t *file;
  const uint8_t *record;
  size_t length;
  int store, slot;  // slot: -1 when it is already installed
};

static void freeParts(Part *parts, int count) {
  for (int i = 0; i < count; i++) {
    free(parts[i].file);
    parts[i].file = NULL;
  }
}

// Reads and checks every file. False with the reason in `message`; what was read is freed.
static bool loadParts(const char *const *paths, int count, Part *parts, char *message, size_t messageSize) {
  memset(parts, 0, sizeof(Part) * DLC_MAX_PARTS);
  for (int i = 0; i < count; i++) {
    size_t size = 0;
    parts[i].file = readWholeFile(paths[i], &size);
    if (!parts[i].file) {
      snprintf(message, messageSize, "Can't read that file");
      freeParts(parts, i + 1);
      return false;
    }
    parts[i].record = findRecord(parts[i].file, size, &parts[i].length);
    const char *refusal = "";
    parts[i].store = parts[i].record ? storeFor(parts[i].record, parts[i].length, &refusal) : NO_STORE;
    if (!parts[i].record || parts[i].store == NO_STORE || parts[i].length > STORES[parts[i].store].slotBytes) {
      snprintf(message, messageSize, "%s", parts[i].record && parts[i].store == NO_STORE ? refusal : "That file is damaged");
      freeParts(parts, i + 1);
      return false;
    }
  }
  return true;
}

bool dlcInstallFiles(const char *const *paths, int count, char *message, size_t messageSize) {
  if (count < 1 || count > DLC_MAX_PARTS) {
    snprintf(message, messageSize, count < 1 ? "No files found for pierce" : "Too many parts");
    return false;
  }
  Part parts[DLC_MAX_PARTS];
  if (!loadParts(paths, count, parts, message, messageSize))
    return false;
  for (int i = 0; i < count; i++) {
    if (parts[i].store == DLC_STAMPS && !stampCardKnown()) {
      snprintf(message, messageSize, "This P's can't take stamp cards");
      freeParts(parts, count);
      return false;
    }
  }
  // Plan every part first: nothing is written unless all of them fit.
  uint32_t taken[DLC_STORE_COUNT] = {};
  int toWrite = 0;
  bool ok = true;
  for (int i = 0; i < count && ok; i++) {
    const Store &store = STORES[parts[i].store];
    parts[i].slot = -1;
    if (recordInStore(parts[i].store, parts[i].record, parts[i].length)) {
      for (int slot = 0; parts[i].store == DLC_FRIDGE && slot < store.slots; slot++) {
        if (inFridge(slot) && slotHolds(store, slot, parts[i].record, parts[i].length)) {  // one more of it
          if (countInFridge(slot) < FRIDGE_MOST) {
            setInFridge(slot, countInFridge(slot) + 1);
            toWrite++;
          }
          break;
        }
      }
      if (parts[i].store == DLC_STAMPS && !stampCardOwned()) {
        setStampCard(STAMP_NEW);
        toWrite++;
      }
      continue;
    }
    for (int slot = 0; slot < store.slots && parts[i].slot < 0; slot++) {
      if (!(taken[parts[i].store] & (1u << slot)) && !dlcSlotUsed(parts[i].store, slot) &&
          (parts[i].store == DLC_STAMPS || parts[i].store == DLC_FRIDGE || slotErased(store, slot, parts[i].length)))
        parts[i].slot = slot;
    }
    if (parts[i].slot < 0) {
      if (parts[i].store == DLC_STAMPS)
        snprintf(message, messageSize, "Remove the other stamp card first");
      else
        snprintf(message, messageSize, "%s is full: remove one first", store.name);
      ok = false;
    } else {
      taken[parts[i].store] |= 1u << parts[i].slot;
      toWrite++;
    }
  }
  for (int i = 0; i < count && ok; i++) {
    if (parts[i].slot >= 0 && (parts[i].store == DLC_STAMPS || parts[i].store == DLC_FRIDGE))  // what is left of a card the game threw away, of food eaten
      ok = writeToRom(slotOffset(STORES[parts[i].store], parts[i].slot), NULL, STORES[parts[i].store].slotBytes, true);
    if (parts[i].slot >= 0 && !writeToRom(slotOffset(STORES[parts[i].store], parts[i].slot), parts[i].record, parts[i].length, false)) {
      snprintf(message, messageSize, "Out of memory");
      ok = false;
    } else if (parts[i].slot >= 0 && parts[i].store == DLC_FRIDGE) {
      setInFridge(parts[i].slot, 1);
    } else if (parts[i].slot >= 0 && parts[i].store == DLC_STAMPS) {
      setStampCard(STAMP_NEW);
    }
  }
  if (ok)
    snprintf(message, messageSize, !toWrite ? (parts[0].store == DLC_FRIDGE ? "3 in the fridge: no more fit" : "Already installed") : parts[0].store == DLC_FRIDGE ? "In the fridge now" : gameHasShops() && parts[0].store <= DLC_SNACKS ? "In the restaurant now" : "Installed");
  freeParts(parts, count);
  return ok;
}

bool dlcFilesInstalled(const char *const *paths, int count) {
  Part parts[DLC_MAX_PARTS];
  char message[48];
  if (count < 1 || count > DLC_MAX_PARTS || !loadParts(paths, count, parts, message, sizeof message))
    return false;
  bool all = true;
  for (int i = 0; i < count && all; i++)
    all = recordInStore(parts[i].store, parts[i].record, parts[i].length) && (parts[i].store != DLC_STAMPS || stampCardOwned());
  freeParts(parts, count);
  return all;
}

int dlcStoreOf(const uint8_t *file, size_t size, bool *later) {
  *later = false;
  size_t length = 0;
  const char *refusal;
  const uint8_t *record = findRecord(file, size, &length);
  const int store = record ? storeFor(record, length, &refusal) : NO_STORE;
  if (store == NO_STORE || length > STORES[store].slotBytes)
    return -1;
  if (gameIsPs())
    *later = (store == DLC_DESTINATIONS && record[CATEGORY_OFFSET] == 0x47) || (store == DLC_RECIPES && !memcmp(record + ID_OFFSET, "idn_rec", 7));
  else if (gameIsIdl())
    *later = store == DLC_DAILY_ITEMS && record[FLAG_OFFSET] == 0x00;
  else if (gameHasShops())
    *later = store == DLC_FRIDGE && record[FLAG_OFFSET] == 0x02;  // a snack
  return store;
}

bool dlcRemoveSlot(int store, int slot) {
  if (store < 0 || store >= DLC_STORE_COUNT || slot < 0 || slot >= STORES[store].slots)
    return false;
  if (store == DLC_FRIDGE)
    setInFridge(slot, 0);
  if (store == DLC_STAMPS && stampCardKnown())
    setStampCard(0);
  return writeToRom(slotOffset(STORES[store], slot), NULL, STORES[store].slotBytes, true);
}

// The name in a record is UTF-16, big-endian: anything outside ASCII comes out as '?'.
static void recordName(uint32_t at, char *out, size_t size) {
  size_t n = 0;
  for (size_t i = NAME_OFFSET; i + 1 < NAME_END && n + 1 < size; i += 2) {
    const uint8_t high = *romAt(at + i), low = *romAt(at + i + 1);
    if (!high && !low)
      break;
    out[n++] = !high && low >= 0x20 && low < 0x7F ? (char)low : '?';
  }
  out[n] = 0;
}

// m!x, Meets, On and Some: that name is Japanese in all of them. The name the game shows is there too, in its own letters: only the Latin
// ones are known here, so anything else goes by its place ("Fridge 3").
constexpr uint32_t SHOWN_NAME_OFFSET = 0x5E;
constexpr int SHOWN_NAME_LETTERS = 14;
static void shownName(int store, int slot, char *out, size_t size) {
  const uint32_t at = slotOffset(STORES[store], slot) + SHOWN_NAME_OFFSET;
  size_t n = 0;
  bool latin = true;
  for (int i = 0; i < SHOWN_NAME_LETTERS && latin && n + 1 < size; i++) {
    const int letter = *romAt(at + 2 * i) << 8 | *romAt(at + 2 * i + 1);
    if (!letter || letter == 0xFFFF)
      break;
    const char c = letter >= 2272 && letter < 2298 ? 'A' + letter - 2272 : letter >= 1248 && letter < 1274 ? 'A' + letter - 1248 : letter == 2156 ? ' ' : 0;
    latin = c != 0;
    if (latin)
      out[n++] = c;
  }
  out[n] = 0;
  if (!latin || n < 2)
    snprintf(out, size, "%s %d", STORES[store].name, slot + 1);
}

static char *names = NULL;

void dlcForgetNames() {
  free(names);
  names = NULL;
}

bool dlcSlotName(int store, int slot, char *out, size_t size) {
  const Store &s = STORES[store];
  const uint32_t at = slotOffset(s, slot);
  if (gameHasShops())
    shownName(store, slot, out, size);
  else
    recordName(at, out, size);
  if (!names) {
    size_t bytes = 0;
    File f = SD.open(namesPath(), FILE_READ);
    const size_t length = f ? f.size() : 0;
    if (f)
      f.close();
    if (length && length <= MAX_NAMES_BYTES)
      names = (char *)readWholeFile(namesPath(), &bytes);
    if (!names)
      return false;
  }
  uint8_t header[LENGTH_OFFSET + 4];
  for (size_t i = 0; i < sizeof header; i++)
    header[i] = *romAt(at + i);
  const size_t length = declaredLength(header, s.slotBytes);
  if (!length)
    return false;
  uint32_t crc = 0;
  for (uint32_t done = 0; done < length;) {  // the record can cross pages: each page is its own run of memory
    const size_t chunk = min<size_t>(length - done, ROM_PAGE_BYTES - ((at + done) % ROM_PAGE_BYTES));
    crc = esp_rom_crc32_le(crc, romAt(at + done), chunk);
    done += chunk;
  }
  char key[12];
  snprintf(key, sizeof key, "%08x\t", (unsigned)crc);
  const char *line = strstr(names, key);
  if (!line)
    return false;
  line += 9;
  size_t n = 0;
  while (line[n] && line[n] != '\n' && line[n] != '\r' && n + 1 < size) {
    out[n] = line[n];
    n++;
  }
  out[n] = 0;
  return true;
}

void dlcInstallFile(const char *path) {
  if (!runningFromCard()) {
    Serial.println("[dlc] a ROM with downloads must be running from the card");
    return;
  }
  char message[48];
  const bool ok = dlcInstallFiles(&path, 1, message, sizeof message);
  Serial.printf("[dlc] %s: %s\n", ok ? "ok" : "refused", message);
}

// ---- a Deco Pierce plugged in ------------------------------------------------------------------------------------------------
// The pierce's chip is 256 KB: nothing until 0x1000 (where a P's writes its mark when it links the pierce), a header there, and from
// 0x2000 its downloads one after another. The game reads it through core/inc/periph.h. The first sector is blanked in the copy, so a
// pierce dumped after someone linked it is a new pierce again; what the game writes stays in the copy.
constexpr size_t PIERCE_MIN_BYTES = 0x3000, PIERCE_MAX_BYTES = 0x100000, PIERCE_MARK_BYTES = 0x1000, PIERCE_RECORDS_UNTIL = 0x4000;
static uint8_t *pierceImage = NULL;
static char piercePath[160] = "";

void dlcPierceTakeOut() {
  if (!pierceImage)
    return;
  periph_pierce_plug(E, NULL, 0);
  free(pierceImage);
  pierceImage = NULL;
  Serial.printf("[dlc] Deco Pierce taken out: %s\n", piercePath);
  piercePath[0] = 0;
}

bool dlcPierceIsPluggedIn(const char *path) {
  return pierceImage && (!path || !strcasecmp(path, piercePath));
}

// A P's keeps one pierce linked. It looks for that pierce every 4 hours, and lets go of it when it was not there for the third time: NOT
// FOUND, WILL BE UNLINKED, UNLINKED!. Here the clock for that stands still (psKeepPiercesLinked, game.cpp), and with one linked the game
// takes no other, so whoever had linked a real pierce was left with it for good. This puts the clock to the end of the third wait; the
// game does the rest once its Tamagotchi is at home.
constexpr uint32_t PIERCE_STATE = 0x139E;    // 0 none, 2 linked, 4 and 8 after the first two times
constexpr uint32_t PIERCE_SECONDS = 0x13CE;  // until it looks again, 16 bits
static bool pierceStateKnown() {             // the code that counts them down, up to the instruction itself, in a firmware with these addresses
  static const uint8_t CODE[12] = {0x4f, 0xc0, 0xe5, 0x6c, 0x54, 0x2c, 0x04, 0x68, 0x04, 0x18, 0x54, 0x2c};
  if (!gameIsPs())
    return false;
  for (const PsFirmware &ps : PS_FIRMWARES) {
    if (!memcmp(romAt(ps.countdown - sizeof CODE), CODE, sizeof CODE))
      return true;
  }
  return false;
}

bool dlcPierceIsLinked() {
  return pierceStateKnown() && mem_read8(E, PIERCE_STATE) != 0;
}

void dlcPierceUnlink() {
  if (!dlcPierceIsLinked())
    return;
  dlcPierceTakeOut();
  mem_write8(E, PIERCE_STATE, 8);
  mem_write8(E, PIERCE_SECONDS, 0);
  mem_write8(E, PIERCE_SECONDS + 1, 0);
  Serial.println("[dlc] the game unlinks its pierce now");
}

bool dlcPiercePlugIn(const char *path, char *message, size_t messageSize) {
  if (!gameIsPs() || !runningFromCard()) {
    snprintf(message, messageSize, "Only for a P's on the card");
    return false;
  }
  File f = SD.open(path, FILE_READ);
  if (!f) {
    snprintf(message, messageSize, "Can't read that file");
    return false;
  }
  const size_t size = f.size();
  const bool sized = size >= PIERCE_MIN_BYTES && size <= PIERCE_MAX_BYTES;
  uint8_t *image = sized ? (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM) : NULL;
  const bool read = image && f.read(image, size) == size;
  f.close();
  bool pierce = false;  // its first download, just past 0x2000
  for (size_t at = PIERCE_MARK_BYTES; read && !pierce && at + 6 <= PIERCE_RECORDS_UNTIL; at++)
    pierce = !memcmp(image + at, "TAMAGO", 6);
  if (!pierce) {
    free(image);
    snprintf(message, messageSize, !sized ? "Not a Deco Pierce file" : !image ? "Out of memory" : !read ? "Can't read that file" : "Not a Deco Pierce file");
    return false;
  }
  memset(image, 0xFF, PIERCE_MARK_BYTES);
  dlcPierceTakeOut();
  pierceImage = image;
  strlcpy(piercePath, path, sizeof piercePath);
  periph_pierce_plug(E, image, (uint32_t)size);
  Serial.printf("[dlc] Deco Pierce plugged in: %s, %u bytes\n", path, (unsigned)size);
  snprintf(message, messageSize, "Plugged in");
  return true;
}

void dlcPrintStores() {
  if (!runningFromCard()) {
    Serial.println("[dlc] a ROM with downloads must be running from the card");
    return;
  }
  for (int store = 0; store < DLC_STORE_COUNT; store++) {
    if (!STORES[store].slots)
      continue;
    Serial.printf("[dlc] %s: %d of %d\n", STORES[store].name, dlcStoreUsed(store), STORES[store].slots);
    for (int slot = 0; slot < STORES[store].slots; slot++) {
      if (!dlcSlotUsed(store, slot))
        continue;
      char name[56];
      const bool known = dlcSlotName(store, slot, name, sizeof name);
      Serial.printf("[dlc]   %d: %s%s\n", slot, name, known ? "" : " (not from the card)");
    }
  }
  if (pierceImage)
    Serial.printf("[dlc] Deco Pierce plugged in: %s, the game has read %u bytes of it\n", piercePath, (unsigned)periph_pierce_reads);
  dlcForgetNames();
}
