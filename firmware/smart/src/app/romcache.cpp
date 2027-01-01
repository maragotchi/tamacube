#include "romcache.h"

#include <SD.h>
#include <SPI.h>
#include <TamaBoard.h>
#include <board_card.h>
#include <card_pages.h>
#include <esp_heap_caps.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <miniz.h>

#include "../core/smart_flash.h"
#include "../core/smart_if.h"
#include "cardslot.h"

extern Preferences prefs;  // smart.ino

static const char *romPath = "/smart.bin";  // or where boardAppRomFind found it (romCacheBegin)
constexpr const char *CARRIED_KEY = "smcarry";  // checksum of the flash saves copied into the card's file (present: done, never again)
constexpr const char *ON_CARD_KEY = "smoncard";  // the game has run from the card: never fall back to the older copy in flash
constexpr int PAGE_BYTES = 4096;
constexpr int PAGE_COUNT = 4096;      // 16 MB
constexpr int POOL_MAX_PAGES = 1700;  // cached pages: about 6.6 MB of PSRAM
// What the cache leaves free, however long the game has run: the menu's canvas and kept panel (829 KB), the game list with its picture
// (38 KB) and, when another game is picked there, the state for coming back (92 KB): about 960 KB, held all at once. It was 900,000
// until 28 November: enough for the menu, not for the state, so after a long session the Smart would not have come back where it was.
constexpr size_t PSRAM_KEPT_FREE = 1200000;
constexpr uint32_t CARD_CLOCK_HZ = 20000000;
constexpr int SAVE_BATCH = 40;
constexpr int SAVES_FIRST = 4092, SAVES_LAST = 4093;  // the only pages the game ever writes: its whole save
// Read in the background (romCachePreloadStep), first things first: the program with the tables every screen uses, then the pictures and
// sounds many screens share (which ones: every screen was run on the PC and the pages it read were noted), then what lies behind a page
// the game had to wait for, because a character's or a room's pictures lie together.
struct PageRange {
  uint16_t first, last;
};
constexpr PageRange PRELOAD[] = {{0, 345}, {1742, 1865}, {494, 600}, {4092, 4095}, {371, 371}, {625, 726}};
constexpr int PRELOAD_RANGES = sizeof PRELOAD / sizeof PRELOAD[0], READ_AHEAD_PAGES = 12;
// Once the pool is full (some 950 pages) a page can only have the buffer of another one. SPARE_KEPT pages are kept that nobody is using, and
// reading ahead leaves the last SPARE_FOR_PICTURES of them alone: a new picture needs some 20 pages at once.
constexpr int SPARE_KEPT = 96, SPARE_FOR_PICTURES = 48;
constexpr int SPARE_WAIT_MS = 40;  // how long the picture's task waits for one

extern "C" {
uint16_t **fl_tbl;  // page -> its cached copy (null = not loaded); internal RAM, every ROM read goes through it
uint8_t *fl_dirty;             // pages the game changed
volatile uint8_t fl_any_dirty;
}

static SPIClass cardSpi(HSPI);
static File romFile;
static uint32_t romSize = 0;
static uint32_t romBase = 0;  // the "SmacardVer" dump has 0x400 bytes in front of the flash image
static SemaphoreHandle_t cardMutex;
static volatile TaskHandle_t rendererTask = NULL;

// Where the flash image starts in the card file: the "SmacardVer" dump has 0x400 bytes in front of it.
static uint32_t imageBase(File &f) {
  static const char HEADER[] = "GP-SPIF-HEADER--";
  char head[16];
  if (f.seek(0) && f.read((uint8_t *)head, 16) == 16 && !memcmp(head, HEADER, 16))
    return 0;
  return f.seek(0x400) && f.read((uint8_t *)head, 16) == 16 && !memcmp(head, HEADER, 16) ? 0x400 : 0;
}

static uint16_t **pool;     // PSRAM, like the unpacker's buffers: rarely used, and the translated code needs the internal RAM
static uint16_t *poolPage;
static int poolCount = 0;
static volatile bool poolFull = false;
constexpr uint16_t NO_BUFFER = 0xFFFF;
static uint16_t *bufferOf;  // page -> its place in the pool
// Spare pages: in the pool, but not in fl_tbl, so nobody is reading them. They were read ahead and not asked for yet, or put aside
// (romCacheKeepSpare). Whoever asks for one has it back at once; the one that has been spare the longest goes when a buffer is needed.
// The list goes in a ring through the pool's places, from SPARE_ENDS (which is no place) to the longest spare and on to the latest.
constexpr uint16_t SPARE_ENDS = POOL_MAX_PAGES;
static uint16_t *spareNext, *sparePrev;
static volatile int spareCount = 0;
static uint8_t *readAhead;  // pages that lie behind one the game asked for
static volatile bool aheadWanted = false, preloading = false, preloadOff = false;
static uint32_t noPageForPicture = 0;
static uint32_t loads = 0, evicts = 0, loadMs = 0, loadedAhead = 0, longestLoadUs = 0;
static uint64_t loadUs = 0;

// What the card (or the flash save area) holds for each page, as a checksum: the game erases its save pages and writes the same bytes
// back on every waking and after play, and saving those unchanged pages was most of the card's writes. PSRAM.
static uint32_t *savedCrc;
static uint8_t *savedCrcKnown;  // 0: the page's stored contents are not known (not read yet, or the read failed)
static uint16_t *saveCopy;      // the page as it is written: the checksum is of exactly what went to the card
static volatile bool saveUnchanged = false;  // the stress test ('Z') writes pages that did not change, on purpose
static uint32_t savesSkipped = 0;

static uint32_t pageCrc(const void *page) {
  return esp_rom_crc32_le(0, (const uint8_t *)page, PAGE_BYTES);
}
static void noteStored(uint32_t page, const void *contents, bool known) {
  if (!savedCrc)
    return;
  savedCrc[page] = known ? pageCrc(contents) : 0;
  savedCrcKnown[page] = known;
}

void romCacheSetRendererTask(TaskHandle_t task) {
  rendererTask = task;
}
void romCacheLock() {
  xSemaphoreTake(cardMutex, portMAX_DELAY);
}
void romCacheUnlock() {
  xSemaphoreGive(cardMutex);
}

RomCacheStats romCacheStats() {
  const RomCacheStats stats = {poolCount, loads, evicts, loadMs, loadedAhead, spareCount, longestLoadUs, noPageForPicture};
  longestLoadUs = 0;
  return stats;
}

// ---- the ROM in the chip's flash (tools/smartpack.py writes this layout) ------------------------------------------------------

constexpr esp_partition_subtype_t PACK_SUBTYPE = (esp_partition_subtype_t)0x43;
constexpr uint16_t NO_SLOT = 0xFFFF;
constexpr int MAX_SLOTS = PAGE_BYTES / sizeof(uint16_t);  // what the one sector of the save map holds

struct PackHeader {
  char magic[4];  // "SPK1"
  uint32_t pageCount, tableOffset, saveOffset;
};
struct PackEntry {
  uint32_t offset, length;  // length 0: an erased page; PAGE_BYTES: stored as it is; else raw deflate
};

static const esp_partition_t *pack = NULL;  // not NULL: the ROM is in flash
static PackEntry *packTable;
static uint8_t *packInput;
static tinfl_decompressor *packInflater;
static uint16_t *slotOfPage;  // page -> its slot in the save area
static uint32_t saveMapOffset, saveSlotsOffset;
static int slotCount, nextSlot;
static volatile bool cardFailed = false;  // the card stopped answering and would not come back: the game must stop

// Allocations that failed anywhere (the file system's included): a card restart reports them, to tell a lack of memory from a dead card.
static volatile uint32_t allocFails = 0, allocFailSize = 0, allocFailCaps = 0;
static void noteFailedAlloc(size_t size, uint32_t caps, const char *) {
  allocFails++;
  allocFailSize = size;
  allocFailCaps = caps;
}

// Go-idle (CMD0) sent to the card by hand at 400 kHz, outside the file system: 0x01 is a card that answers, 0xff one that does not.
// Only for a card that is not mounted: it resets the card's state.
static uint8_t cardProbe() {
  cardSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  pinMode(SD_CS, OUTPUT);
  cardSpi.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
  digitalWrite(SD_CS, HIGH);
  for (int i = 0; i < 10; i++)
    cardSpi.transfer(0xff);
  digitalWrite(SD_CS, LOW);
  static const uint8_t cmd0[] = {0x40, 0, 0, 0, 0, 0x95};
  for (uint8_t b : cmd0)
    cardSpi.transfer(b);
  uint8_t r = 0xff;
  for (int i = 0; i < 10 && r == 0xff; i++)
    r = cardSpi.transfer(0xff);
  digitalWrite(SD_CS, HIGH);
  cardSpi.transfer(0xff);
  cardSpi.endTransaction();
  return r;
}

// The game's saves go into the file where it lies, so the map of its pages stays true (card_pages.h).
static CardPages cardPages;

static bool readPageThroughFile(uint32_t page, void *out) {
  return romFile.seek(romBase + page * (uint32_t)PAGE_BYTES) && romFile.read((uint8_t *)out, PAGE_BYTES) == PAGE_BYTES;
}

static void mapRomFile() {
  const int64_t t0 = esp_timer_get_time();
  const int found = cardPages.begin(romPath, romBase, PAGE_BYTES, PAGE_COUNT);
  Serial.printf("[card] %d of %d ROM pages found on the card in %u ms (clusters of %u bytes): these are read straight from it\n", found, PAGE_COUNT,
                (unsigned)((esp_timer_get_time() - t0) / 1000), (unsigned)cardPages.clusterBytes());
}

// The card stopped answering (it happened once while a photo was saved): start it again and reopen the ROM. With the card lock held.
// Every restart prints a [card] line: the internal RAM it had, which step failed, and whether the card itself still answers.
static bool cardRemount(const char *why) {
  const uint32_t failsBefore = allocFails;
  const unsigned freeBefore = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 largestBefore = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  const uint32_t t0 = millis();
  if (romFile)
    romFile.close();
  cardSlotCardRestarting();  // a TamaSma Card's file is open on the same card
  SD.end();
  cardSpi.end();
  delay(50);
  const bool mounted = boardCardStart(cardSpi, true);
  if (mounted)
    romFile = SD.open(romPath, "r+");  // one handle for reading pages and saving them: a second, opened per save, cost internal RAM
  const bool ok = mounted && romFile;
  if (ok)
    mapRomFile();  // it may be another card, or a copy in another place
  const int probe = mounted ? -1 : cardProbe();
  Serial.printf("[card] restart (%s): %s in %u ms; internal free %u, largest block %u before; mount %s, file %s", why,
                ok ? "fine" : "FAILED", (unsigned)(millis() - t0), freeBefore, largestBefore, mounted ? "ok" : "failed",
                romFile ? "open" : "not open");
  if (probe >= 0)
    Serial.printf(", the card answers go-idle with 0x%02x (%s)", probe, probe == 0x01 ? "it is there" : "nothing");
  Serial.printf("; failed allocations %u (the last %u bytes, caps 0x%x)\n", (unsigned)(allocFails - failsBefore),
                (unsigned)allocFailSize, (unsigned)allocFailCaps);
  return ok;
}

// Diagnostics (serial 'C'): the same restart a failed read or save does, on purpose, while the game runs.
void romCacheRestartCard() {
  if (pack) {
    Serial.println("[card] the ROM is in flash: no card to restart");
    return;
  }
  romCacheLock();
  cardRemount("asked over serial");
  romCacheUnlock();
}

bool romCacheFailed() {
  return cardFailed;
}

const char *romCachePath() {
  return romPath;
}

bool romCacheOnCard() {
  return !pack && romFile;
}

static bool flashRomBegin() {
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, PACK_SUBTYPE, "smartrom");
  PackHeader header;
  if (!p || esp_partition_read(p, 0, &header, sizeof header) != ESP_OK || memcmp(header.magic, "SPK1", 4) ||
      header.pageCount != PAGE_COUNT || header.saveOffset + 2 * PAGE_BYTES > p->size) {
    return false;
  }
  packTable = (PackEntry *)heap_caps_malloc(PAGE_COUNT * sizeof(PackEntry), MALLOC_CAP_SPIRAM);
  slotOfPage = (uint16_t *)heap_caps_malloc(PAGE_COUNT * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  uint16_t *map = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  packInput = (uint8_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  packInflater = (tinfl_decompressor *)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
  if (!packTable || !slotOfPage || !map || !packInput || !packInflater)
    return false;
  esp_partition_read(p, header.tableOffset, packTable, PAGE_COUNT * sizeof(PackEntry));

  saveMapOffset = header.saveOffset;
  saveSlotsOffset = saveMapOffset + PAGE_BYTES;
  slotCount = min<int>(MAX_SLOTS, (p->size - saveSlotsOffset) / PAGE_BYTES);
  esp_partition_read(p, saveMapOffset, map, PAGE_BYTES);
  memset(slotOfPage, 0xFF, PAGE_COUNT * sizeof(uint16_t));
  nextSlot = 0;
  while (nextSlot < slotCount && map[nextSlot] < PAGE_COUNT) {
    slotOfPage[map[nextSlot]] = nextSlot;
    nextSlot++;
  }
  free(map);
  pack = p;
  Serial.printf("[smart] ROM in flash: %d of %d save slots in use\n", nextSlot, slotCount);
  return true;
}

// The game saved while the ROM ran from flash goes into the card's /smart.bin, so moving the ROM to the card keeps the pet.
// The flash saves' checksum is kept in NVS: they are copied again only after they change (the game was played from flash
// since), never over saves the card made later.
static void carryFlashSavesToCard() {
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, PACK_SUBTYPE, "smartrom");
  PackHeader header;
  if (!p || esp_partition_read(p, 0, &header, sizeof header) != ESP_OK || memcmp(header.magic, "SPK1", 4) ||
      header.pageCount != PAGE_COUNT || header.saveOffset + 2 * PAGE_BYTES > p->size) {
    return;
  }
  uint16_t *map = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  uint8_t *page = (uint8_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  if (!map || !page || esp_partition_read(p, header.saveOffset, map, PAGE_BYTES) != ESP_OK) {
    free(map);
    free(page);
    return;
  }
  const uint32_t slotsOffset = header.saveOffset + PAGE_BYTES;
  const int slots = min<int>(MAX_SLOTS, (p->size - slotsOffset) / PAGE_BYTES);
  int used = 0;
  uint32_t crc = 0;
  while (used < slots && map[used] < PAGE_COUNT) {
    if (esp_partition_read(p, slotsOffset + (uint32_t)used * PAGE_BYTES, page, PAGE_BYTES) != ESP_OK)
      break;
    crc = esp_rom_crc32_le(crc, (const uint8_t *)&map[used], sizeof map[used]);
    crc = esp_rom_crc32_le(crc, page, PAGE_BYTES);
    used++;
  }
  if (!used || prefs.isKey(CARRIED_KEY)) {  // once only: a later change in flash is an old game run while the card was away, not newer than the card's
    free(map);
    free(page);
    return;
  }
  File out = SD.open(romPath, "r+");
  const uint32_t base = out ? imageBase(out) : 0;
  bool ok = out && out.size() >= base + (size_t)PAGE_COUNT * PAGE_BYTES;
  for (int i = 0; ok && i < used; i++) {
    ok = esp_partition_read(p, slotsOffset + (uint32_t)i * PAGE_BYTES, page, PAGE_BYTES) == ESP_OK &&
         out.seek(base + (uint32_t)map[i] * PAGE_BYTES) && out.write(page, PAGE_BYTES) == PAGE_BYTES;
  }
  if (out)
    out.close();
  if (ok) {
    SD.remove("/smart.sav");  // a resume state (src/app/resume.cpp) belongs to the card's old pages, not these
    prefs.putUInt(CARRIED_KEY, crc);
    Serial.printf("[smart] the game saved in flash (%d pages) copied into %s\n", used, romPath);
  } else {
    Serial.printf("[smart] could not copy the game saved in flash into %s (it must be the whole 16 MB ROM)\n", romPath);
  }
  free(map);
  free(page);
}

// The page's saved copy if the game changed it, else its compressed original.
static bool flashReadPage(uint32_t page, uint8_t *out) {
  if (slotOfPage[page] != NO_SLOT)
    return esp_partition_read(pack, saveSlotsOffset + (uint32_t)slotOfPage[page] * PAGE_BYTES, out, PAGE_BYTES) == ESP_OK;
  const PackEntry &e = packTable[page];
  if (e.length == 0) {
    memset(out, 0xff, PAGE_BYTES);
    return true;
  }
  if (e.length == PAGE_BYTES)
    return esp_partition_read(pack, e.offset, out, PAGE_BYTES) == ESP_OK;
  if (e.length > PAGE_BYTES || esp_partition_read(pack, e.offset, packInput, e.length) != ESP_OK)
    return false;
  size_t inputBytes = e.length, outputBytes = PAGE_BYTES;
  tinfl_init(packInflater);
  const tinfl_status status = tinfl_decompress(packInflater, packInput, &inputBytes, out, out, &outputBytes,
                                               TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  return status == TINFL_STATUS_DONE && outputBytes == PAGE_BYTES;
}

// A page keeps its slot once it has one. The map entry is written last, into erased flash: a power cut before it only loses
// this one save.
static bool flashSavePage(uint32_t page, const uint8_t *data) {
  const bool isNew = slotOfPage[page] == NO_SLOT;
  if (isNew && nextSlot >= slotCount) {
    Serial.println("[smart] the flash save area is full");
    return false;
  }
  const uint16_t slot = isNew ? (uint16_t)nextSlot : slotOfPage[page];
  const uint32_t offset = saveSlotsOffset + (uint32_t)slot * PAGE_BYTES;
  if (esp_partition_erase_range(pack, offset, PAGE_BYTES) != ESP_OK ||
      esp_partition_write(pack, offset, data, PAGE_BYTES) != ESP_OK) {
    return false;
  }
  if (isNew) {
    const uint16_t entry = (uint16_t)page;
    if (esp_partition_write(pack, saveMapOffset + (uint32_t)slot * sizeof entry, &entry, sizeof entry) != ESP_OK)
      return false;
    slotOfPage[page] = slot;
    nextSlot++;
  }
  return true;
}

static void addSpare(uint16_t at) {
  const uint16_t last = sparePrev[SPARE_ENDS];
  spareNext[last] = at;
  sparePrev[at] = last;
  spareNext[at] = SPARE_ENDS;
  sparePrev[SPARE_ENDS] = at;
  spareCount = spareCount + 1;
}
static void removeSpare(uint16_t at) {
  spareNext[sparePrev[at]] = spareNext[at];
  sparePrev[spareNext[at]] = sparePrev[at];
  spareCount = spareCount - 1;
}

// Puts pages in use aside, until there are enough spare ones for what comes next: every page in turn, but not one that waits to be
// saved. Only the game's task may do this, between two runs of the game: then nobody has the page in hand but perhaps the picture's
// task, which is done with its row long before the page's turn to go comes. A page the game still uses is back at its first touch.
void romCacheKeepSpare() {
  static int next = 0;
  if (!poolFull || spareCount >= SPARE_KEPT || xSemaphoreTake(cardMutex, 0) != pdTRUE)
    return;
  for (int looked = 0; looked < poolCount && spareCount < SPARE_KEPT; looked++) {
    next = next + 1 < poolCount ? next + 1 : 0;
    const uint16_t page = poolPage[next];
    if (bufferOf[page] == next && fl_tbl[page] && !fl_dirty[page]) {
      fl_tbl[page] = NULL;
      addSpare((uint16_t)next);
    }
  }
  romCacheUnlock();
}

// A buffer for a page: a new one while PSRAM lasts, else that of a spare page, as long as `leave` of them remain. NULL: none to be had.
// `at`: its place in the pool.
//
// Until 24 December 2026 the picture's task was refused one when the pool was full, because it might have taken a page the game was
// reading. It drew an erased page for every picture that was not in memory yet: white and black boxes on a date.
static uint16_t *takeBuffer(uint32_t page, int leave, uint16_t *at) {
  if (poolCount < POOL_MAX_PAGES && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > PSRAM_KEPT_FREE) {
    uint16_t *b = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
    if (b) {
      pool[poolCount] = b;
      poolPage[poolCount] = page;
      *at = (uint16_t)poolCount++;
      return b;
    }
  }
  poolFull = true;
  if (spareCount <= leave)
    return NULL;
  const uint16_t place = spareNext[SPARE_ENDS], gone = poolPage[place];
  removeSpare(place);
  if (bufferOf[gone] == place)
    bufferOf[gone] = NO_BUFFER;
  poolPage[place] = page;
  *at = place;
  evicts++;
  return pool[place];
}

// The game's own reads always get a buffer: with no spare page (it has asked for a hundred in one go) that of a page in use.
static uint16_t *takeBufferForGame(uint32_t page, uint16_t *at) {
  static int next = 0;
  uint16_t *b = takeBuffer(page, 0, at);
  for (int looked = 0; !b && looked < poolCount; looked++) {
    next = next + 1 < poolCount ? next + 1 : 0;
    const uint16_t held = poolPage[next];
    if (bufferOf[held] != next || fl_dirty[held])
      continue;
    fl_tbl[held] = NULL;
    addSpare((uint16_t)next);
    b = takeBuffer(page, 0, at);
  }
  return b;
}

// A page in the pool that is spare: in use from now on.
static uint16_t *takeSpare(uint32_t page) {
  const uint16_t at = bufferOf[page];
  if (at == NO_BUFFER)
    return NULL;
  removeSpare(at);
  return fl_tbl[page] = pool[at];
}

// Called by the core when it touches a page that is not cached.
extern "C" uint16_t *fl_load(uint32_t page) {
  static uint16_t *erasedPage = NULL;
  const bool isRenderer = xTaskGetCurrentTaskHandle() == rendererTask;
  romCacheLock();
  uint16_t *b = fl_tbl[page];
  if (!b)
    b = takeSpare(page);
  if (!b) {
    uint16_t at = 0;
    b = isRenderer ? takeBuffer(page, 0, &at) : takeBufferForGame(page, &at);
    for (int waited = 0; !b && isRenderer && waited < SPARE_WAIT_MS; waited++) {  // the game's task puts some aside after its next run
      romCacheUnlock();
      vTaskDelay(1);
      romCacheLock();
      if (fl_tbl[page] || takeSpare(page)) {  // (the game read this very page in the meantime)
        b = fl_tbl[page];
        romCacheUnlock();
        return b;
      }
      b = takeBuffer(page, 0, &at);
    }
    if (b) {
      const int64_t t0 = esp_timer_get_time();
      const uint32_t offset = page * (uint32_t)PAGE_BYTES;
      bool known = true;  // the buffer holds what is stored
      if (pack) {
        if (!flashReadPage(page, (uint8_t *)b)) {
          Serial.printf("[smart] can't read ROM page %u from flash\n", (unsigned)page);
          memset(b, 0xff, PAGE_BYTES);
          known = false;
        }
      } else if (romBase + offset < romSize) {
        const size_t want = min<uint32_t>(PAGE_BYTES, romSize - romBase - offset);
        size_t got = cardPages.read(page, b) ? want : 0;
        if (!got)
          got = romFile.seek(romBase + offset) ? romFile.read((uint8_t *)b, want) : 0;
        for (int tries = 0; got < want && tries < 3 && !cardFailed; tries++) {  // a page read as 0xff would run as code: never
          Serial.printf("[smart] card read failed at page %u: restarting the card\n", (unsigned)page);
          got = cardRemount("page read failed") && romFile.seek(romBase + offset) ? romFile.read((uint8_t *)b, want) : 0;
        }
        if (got < want) {
          known = false;
          cardFailed = true;
          Serial.println("[smart] the card does not answer: the game stops (nothing more is saved)");
        }
        if (got < PAGE_BYTES)
          memset((uint8_t *)b + got, 0xff, PAGE_BYTES - got);
      } else {
        memset(b, 0xff, PAGE_BYTES);
      }
      noteStored(page, b, known);
      const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
      loads++;
      loadUs += us;
      loadMs = (uint32_t)(loadUs / 1000);
      longestLoadUs = max(longestLoadUs, us);
      bufferOf[page] = at;
      fl_tbl[page] = b;
      if (page > PRELOAD[0].last) {
        memset(readAhead + page + 1, 1, min<int>(READ_AHEAD_PAGES, PAGE_COUNT - 1 - page));
        aheadWanted = true;
      }
    }
  }
  if (!b)
    noPageForPicture++;
  romCacheUnlock();
  if (!b) {  // no buffer to be had: an erased page
    if (!erasedPage) {
      erasedPage = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
      for (int i = 0; i < PAGE_BYTES / 2; i++)
        erasedPage[i] = 0xffff;
    }
    return erasedPage;
  }
  return b;
}

// The next page worth having. -1: none. `full`: there was no room for the last one.
static int nextToPreload(bool full) {
  static int range = 0, at = PRELOAD[0].first, ahead = 0;
  if (full)
    range = PRELOAD_RANGES;
  while (range < PRELOAD_RANGES) {
    if (at > PRELOAD[range].last) {
      if (++range < PRELOAD_RANGES)
        at = PRELOAD[range].first;
    } else if (bufferOf[at] == NO_BUFFER) {
      return at;
    } else {
      at++;
    }
  }
  if (!aheadWanted)
    return -1;
  for (int n = 0; n < PAGE_COUNT; n++, ahead = (ahead + 1) % PAGE_COUNT) {
    if (!readAhead[ahead])
      continue;
    readAhead[ahead] = 0;
    if (bufferOf[ahead] == NO_BUFFER)
      return ahead;
  }
  aheadWanted = false;
  return -1;
}

// One page read in the background, so that the game rarely has to wait for the card: a page at a time, because the game waits for this one
// when it needs the card itself. Never while the game sleeps: the chip may nap at any moment, and not in the middle of a read.
bool romCachePreloadStep() {
  static bool noRoom = false;
  if (pack || preloadOff || cardFailed || !cardPages.pagesFound())
    return false;
  preloading = true;
  bool more = false;
  if (!sm_halted()) {
    romCacheLock();
    const int page = nextToPreload(noRoom);
    uint16_t at = 0;
    if (page >= 0 && cardPages.has(page)) {
      uint16_t *b = takeBuffer(page, SPARE_FOR_PICTURES, &at);
      noRoom = !b;
      if (b) {
        more = cardPages.read(page, b);
        if (more) {
          noteStored(page, b, true);
          bufferOf[page] = at;
          loadedAhead++;
        }
        preloadOff = !more;  // the card did not answer: the game's own reads deal with that
        addSpare(at);
      }
    } else {
      more = page >= 0;  // (its sectors do not lie together: read when the game asks)
    }
    romCacheUnlock();
  }
  preloading = false;
  return more;
}
bool romCachePreloading() {
  return preloading;
}

bool romCacheDirty() {
  if (!fl_any_dirty)
    return false;
  for (int p = 0; p < PAGE_COUNT; p++) {
    if (fl_dirty[p])
      return true;
  }
  fl_any_dirty = 0;
  return false;
}

uint32_t romCacheSavesCrc() {
  uint8_t *page = (uint8_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  uint32_t crc = 0;
  romCacheLock();
  for (int p = SAVES_FIRST; p <= SAVES_LAST; p++) {
    if (!page || !romFile || !readPageThroughFile(p, page)) {
      crc = 0;
      break;
    }
    crc = esp_rom_crc32_le(crc, page, PAGE_BYTES);
  }
  romCacheUnlock();
  free(page);
  return crc;
}

bool romCacheFormatCard() {
  romCacheLock();
  SD.end();
  cardSpi.end();
  cardSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  const bool ok = SD.begin(SD_CS, cardSpi, CARD_CLOCK_HZ, "/sd", 5, true);  // formats only when there is no file system it can read
  if (!ok)
    cardSpi.end();
  romCacheUnlock();
  return ok;
}

bool romCacheSaveStep() {
  for (int p = 0; p < PAGE_COUNT; p++) {
    if (!fl_dirty[p] || !fl_tbl[p])
      continue;
    romCacheLock();  // before the mark goes: without it the page's buffer could be given to another page
    if (!fl_dirty[p] || !fl_tbl[p]) {  // whoever saves at the same time (a game being left does it at once) had it while this one waited
      romCacheUnlock();
      continue;
    }
    fl_dirty[p] = 0;  // cleared before the copy: a write that lands while the page is being saved marks it again
    const uint16_t *data = fl_tbl[p];
    if (saveCopy) {
      memcpy(saveCopy, fl_tbl[p], PAGE_BYTES);
      data = saveCopy;
    }
    const uint32_t crc = pageCrc(data);
    if (saveCopy && savedCrcKnown[p] && savedCrc[p] == crc && !saveUnchanged) {  // the game wrote back what was there: nothing to save
      savesSkipped++;
      romCacheUnlock();
      Serial.printf("[smart] page %d unchanged: not written (%u skipped)\n", p, (unsigned)savesSkipped);
      return true;
    }
    bool ok = false;
    if (pack) {
      ok = flashSavePage(p, (const uint8_t *)data);
    } else {
      for (int tries = 0; !ok && tries < 2 && !cardFailed; tries++) {
        if (tries)
          cardRemount("save failed");  // the card stopped answering: start it again once
        if (romFile) {
          ok = romFile.seek(romBase + (uint32_t)p * PAGE_BYTES) && romFile.write((const uint8_t *)data, PAGE_BYTES) == PAGE_BYTES;
          if (ok)
            romFile.flush();  // on the card now, not only in the file system's buffer
        }
      }
    }
    if (saveCopy) {
      savedCrc[p] = crc;
      savedCrcKnown[p] = ok;  // a failed write may have left anything on the card
    }
    if (!ok)
      fl_dirty[p] = fl_any_dirty = 1;
    romCacheUnlock();
    if (ok)
      Serial.printf("[smart] saved page %d\n", p);
    else
      Serial.println("[smart] SAVE WRITE FAILED");
    return ok;
  }
  return false;
}

// Diagnostics (serial 'Z'): what a photo does to the card, many times over. Each round re-saves `perRound` pages the cache already holds,
// with their contents unchanged (the saved game cannot change), and reads `perRound` pages that are not cached, interleaved. Every
// save and read is timed; failures are counted. Runs with the game stopped (the console's loop task).
void romCacheStress(int rounds, int perRound) {
  uint32_t saves = 0, reads = 0, saveFails = 0, readFails = 0, slowestSave = 0, slowestRead = 0;
  uint16_t *scratch = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  if (!scratch || pack)
    return;
  int nextCached = 0, nextUncached = 0;
  saveUnchanged = true;
  for (int r = 0; r < rounds && !cardFailed; r++) {
    for (int k = 0; k < perRound; k++) {
      while (nextCached < PAGE_COUNT * 2 && !fl_tbl[nextCached % PAGE_COUNT])
        nextCached++;
      const int p = nextCached++ % PAGE_COUNT;
      if (fl_tbl[p]) {
        fl_dirty[p] = 1;
        fl_any_dirty = 1;
        const uint32_t t0 = millis();
        const bool ok = romCacheSaveStep();
        const uint32_t ms = millis() - t0;
        saves++;
        saveFails += !ok;
        slowestSave = max(slowestSave, ms);
      }
      while (nextUncached < PAGE_COUNT * 2 && fl_tbl[nextUncached % PAGE_COUNT])
        nextUncached++;
      const uint32_t q = nextUncached++ % PAGE_COUNT, offset = q * (uint32_t)PAGE_BYTES;
      romCacheLock();
      const uint32_t t1 = millis();
      const bool got = romFile.seek(romBase + offset) && romFile.read((uint8_t *)scratch, PAGE_BYTES) == PAGE_BYTES;
      const uint32_t ms = millis() - t1;
      romCacheUnlock();
      reads++;
      readFails += !got;
      slowestRead = max(slowestRead, ms);
    }
    if (r % 10 == 9)
      Serial.printf("[stress] round %d: saves %u (failed %u, slowest %u ms), reads %u (failed %u, slowest %u ms)\n", r + 1,
                    (unsigned)saves, (unsigned)saveFails, (unsigned)slowestSave, (unsigned)reads, (unsigned)readFails,
                    (unsigned)slowestRead);
  }
  saveUnchanged = false;
  free(scratch);
  Serial.printf("[stress] done: saves %u (failed %u, slowest %u ms), reads %u (failed %u, slowest %u ms), card %s\n", (unsigned)saves,
                (unsigned)saveFails, (unsigned)slowestSave, (unsigned)reads, (unsigned)readFails, (unsigned)slowestRead,
                cardFailed ? "FAILED" : "fine");
}

// Diagnostics (serial 'B'): the same pages read through the file system and straight from the card, timed and compared. Only reads.
void romCacheCompareReads(int count) {
  uint8_t *a = (uint8_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM), *b = (uint8_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  uint32_t usFile = 0, usDirect = 0, longestFile = 0, longestDirect = 0;
  int done = 0, wrong = 0;
  if (a && b && !pack) {
    for (int i = 0; i < count; i++) {
      const uint32_t page = (uint32_t)(i * 1237 + 11) % PAGE_COUNT;  // all over the file
      if (!cardPages.has(page))
        continue;
      romCacheLock();
      const int64_t t0 = esp_timer_get_time();
      const bool okFile = readPageThroughFile(page, a);
      const int64_t t1 = esp_timer_get_time();
      const bool okDirect = cardPages.read(page, b);
      const int64_t t2 = esp_timer_get_time();
      romCacheUnlock();
      done++;
      wrong += !okFile || !okDirect || memcmp(a, b, PAGE_BYTES);
      usFile += (uint32_t)(t1 - t0);
      usDirect += (uint32_t)(t2 - t1);
      longestFile = max(longestFile, (uint32_t)(t1 - t0));
      longestDirect = max(longestDirect, (uint32_t)(t2 - t1));
      delay(1);
    }
  }
  free(a);
  free(b);
  if (done)
    Serial.printf("[card] %d pages, %d wrong: through the file %u us each (longest %u), straight from the card %u us (longest %u)\n", done, wrong,
                  (unsigned)(usFile / done), (unsigned)longestFile, (unsigned)(usDirect / done), (unsigned)longestDirect);
  else
    Serial.println("[card] nothing to compare: the ROM is not read straight from the card");
}

void romCacheSaveAll() {
  for (int i = 0; i < SAVE_BATCH; i++) {
    if (!romCacheSaveStep())
      break;
  }
}

RomStatus romCacheBegin() {
  cardMutex = xSemaphoreCreateMutex();
  heap_caps_register_failed_alloc_callback(noteFailedAlloc);
  fl_tbl = (uint16_t **)heap_caps_calloc(PAGE_COUNT, sizeof(uint16_t *), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  pool = (uint16_t **)heap_caps_malloc(POOL_MAX_PAGES * sizeof(uint16_t *), MALLOC_CAP_SPIRAM);
  poolPage = (uint16_t *)heap_caps_malloc(POOL_MAX_PAGES * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  bufferOf = (uint16_t *)heap_caps_malloc(PAGE_COUNT * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  memset(bufferOf, 0xFF, PAGE_COUNT * sizeof(uint16_t));
  spareNext = (uint16_t *)heap_caps_malloc((SPARE_ENDS + 1) * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  sparePrev = (uint16_t *)heap_caps_malloc((SPARE_ENDS + 1) * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
  spareNext[SPARE_ENDS] = sparePrev[SPARE_ENDS] = SPARE_ENDS;
  readAhead = (uint8_t *)heap_caps_calloc(PAGE_COUNT, 1, MALLOC_CAP_SPIRAM);
  fl_dirty = (uint8_t *)heap_caps_calloc(PAGE_COUNT, 1, MALLOC_CAP_SPIRAM);
  savedCrc = (uint32_t *)heap_caps_calloc(PAGE_COUNT, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
  savedCrcKnown = (uint8_t *)heap_caps_calloc(PAGE_COUNT, 1, MALLOC_CAP_SPIRAM);
  saveCopy = (uint16_t *)heap_caps_malloc(PAGE_BYTES, MALLOC_CAP_SPIRAM);
  if (!savedCrc || !savedCrcKnown || !saveCopy) {  // without them every save is written, as before
    free(savedCrc);
    free(savedCrcKnown);
    free(saveCopy);
    savedCrc = NULL;
    savedCrcKnown = NULL;
    saveCopy = NULL;
  }
  if (!boardCardStart(cardSpi)) {
    Serial.println("[smart] no SD card");
    if (prefs.getBool(ON_CARD_KEY, false) || prefs.isKey(CARRIED_KEY))
      return RomStatus::NoCard;  // the game lives on the card now: the old copy in flash would be an older pet
    return flashRomBegin() ? RomStatus::Ready : RomStatus::NoCard;
  }
  char *place = (char *)heap_caps_malloc(BOARD_PATH_BYTES, MALLOC_CAP_SPIRAM);
  const bool there = place && boardAppRomFind(BOARD_SMART_ROM, place, BOARD_PATH_BYTES);
  if (there)
    romPath = place;  // (kept: the card may have to be started again)
  else
    free(place);
  if (there)
    carryFlashSavesToCard();  // before the file is opened for reading: nothing of it is buffered yet
  romFile = SD.open(romPath, "r+");  // one handle for reading pages and saving them: a second, opened per save, cost internal RAM
  if (!romFile) {
    if (!prefs.getBool(ON_CARD_KEY, false) && !prefs.isKey(CARRIED_KEY) && flashRomBegin())
      return RomStatus::Ready;
    Serial.printf("[smart] %s not found (card free %llu MB): send it with tools/sdput.py\n", romPath,
                  (unsigned long long)((SD.totalBytes() - SD.usedBytes()) >> 20));
    return RomStatus::FileMissing;
  }
  romSize = romFile.size();
  romBase = imageBase(romFile);
  Serial.printf("[smart] %s: %u bytes\n", romPath, (unsigned)romSize);
  mapRomFile();
  if (!prefs.getBool(ON_CARD_KEY, false))
    prefs.putBool(ON_CARD_KEY, true);
  return RomStatus::Ready;
}
