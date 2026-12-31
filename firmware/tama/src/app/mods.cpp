#include "mods.h"

#include <TamaBoard.h>
#include <board_mods.h>
#include <board_touch.h>

#include "app.h"
#include "card_mods.h"
#include "core_exports.h"
#include "game.h"
#include "meets.h"
#include "tamago.h"

// Where the running game has its points. Looked for until found, then kept: it does not move while the game runs.
struct Points {
  uint32_t at;     // Epson: the address in the game's memory; the 6502 games and the Meets: the offset in their RAM
  int digits;      // the 6502 games write them in decimal, two digits a byte, the lowest first: how many bytes. 0: a 32-bit number
  uint32_t most;
};
static Points place = {0, 0, 0};
static bool placed = false;

// ---- the Epson games: Plus Color, iD, iD L, P's, 4U, m!x -----------------------------------------------------------------------------------
// Each keeps the Tamagotchi's record in its RAM and copies it to one page of its flash chip (docs/MODS.md: the addresses in every version
// there is). The page is the same for all games of a kind, the place in RAM differs by a few bytes from version to version.
constexpr int RECORD_BYTES = 0x70;
constexpr uint32_t EPSON_MOST = 99999;  // "99999" in each game's own adding-up
struct EpsonRecord {
  uint32_t page;  // in the flash
  uint32_t ram;   // the part of the RAM it is in
  int ramBytes, points;
};

static EpsonRecord epsonRecord() {
  if (gameIsMix())
    return {0x7FE000, 0x1000, 0x1000, 0x20};
  if (gameIsPs() || gameIs4U())
    return {0xE000, 0x1000, 0x1000, 0x18};
  // The iD of 2009, the iD Melody, Plus Color and Hexagontchi have a chip of 4 MB and the record near its end, the iD L and its sisters 8 MB.
  return {E->dev.rom_size == 0x400000u ? 0x3FE000u : 0xE000u, 0x84000, 0x400, 0x14};
}

static bool findEpson() {
  const EpsonRecord r = epsonRecord();
  uint8_t *ram = (uint8_t *)malloc(r.ramBytes);
  if (!ram)
    return false;
  for (int i = 0; i < r.ramBytes; i++)
    ram[i] = mem_read8(E, r.ram + i);
  const int at = boardFindRecord(rom_ptr(E, r.page), RECORD_BYTES, ram, r.ramBytes, 2);
  free(ram);
  if (at < 0)
    return false;
  place = {r.ram + at + r.points, 0, EPSON_MOST};
  return true;
}

// ---- Tama-Go, Friends, Connection v3, Uratama ----------------------------------------------------------------------------------------------
// Their program names the place itself. Where points are added up, too many are cut to all nines: LDA #$99, a STA for each byte from the lowest
// up, and for an odd number of digits LDA #$09, STA. That is the first run of the kind in all four ROMs, and gives the address and the limit
// ($0320 and 999,999,999 in the Tama-Go and the Friends, $0154 and 9,999 in the v3, $0157 and 99,999 in the Uratama).
static bool findDecimal() {
  uint32_t romBytes = 0;
  const uint8_t *rom = tamagoRom(&romBytes);
  auto stores = [&](uint32_t at, uint32_t address) { return rom[at] == 0x8D && (uint32_t)(rom[at + 1] | rom[at + 2] << 8) == address; };
  for (uint32_t i = 0; rom && i + 24 < romBytes; i++) {
    if (rom[i] != 0xA9 || rom[i + 1] != 0x99 || rom[i + 2] != 0x8D)
      continue;
    const uint32_t lowest = rom[i + 3] | rom[i + 4] << 8;
    int bytes = 0;
    uint32_t most = 0, at = i + 2;
    for (uint32_t worth = 1; bytes < 4 && stores(at, lowest + bytes); at += 3, bytes++, worth *= 100)
      most += 99 * worth;
    if (bytes < 2)
      continue;
    if (rom[at] == 0xA9 && rom[at + 1] == 0x09 && stores(at + 2, lowest + bytes)) {
      most = most * 10 + 9;
      bytes++;
    }
    place = {lowest, bytes, most};
    return true;
  }
  return false;
}

static bool readDecimal(uint32_t *out) {
  uint32_t ramBytes = 0;
  const uint8_t *ram = tamagoRam(&ramBytes);
  if (!ram || place.at + place.digits > ramBytes)
    return false;
  uint32_t value = 0;
  for (int i = place.digits - 1; i >= 0; i--) {
    const uint8_t b = ram[place.at + i];
    if ((b >> 4) > 9 || (b & 15) > 9)
      return false;  // not a number (yet)
    value = value * 100 + (b >> 4) * 10 + (b & 15);
  }
  *out = value;
  return true;
}

static void writeDecimal(uint32_t value) {
  uint32_t ramBytes = 0;
  uint8_t *ram = tamagoRam(&ramBytes);
  for (int i = 0; i < place.digits; i++, value /= 100)
    ram[place.at + i] = (uint8_t)((value % 100 / 10) << 4 | value % 10);
}

// ---- what the menu and the web page ask -------------------------------------------------------------------------------------------------------------
static bool hasPoints() {
  if (game.profile < 0 || game.isE0c6)  // no game, or one of the first handhelds: they have no points
    return false;
  if (game.isTamago) {
    static bool looked = false;  // (through the whole ROM, 1 to 2 ms: once)
    if (!looked)
      placed = findDecimal();
    looked = true;
    return placed;
  }
  return true;
}

static bool points(BoardPoints *out) {
  if (!hasPoints())
    return false;
  if (!placed)
    placed = game.isMeets ? meetsFindPoints(&place.at, &place.most) : findEpson();
  if (!placed)
    return false;
  out->most = place.most;
  if (game.isTamago)
    return readDecimal(&out->now);
  if (game.isMeets) {
    out->now = meetsPoints(place.at);
    return true;
  }
  out->now = 0;
  for (int i = 3; i >= 0; i--)
    out->now = out->now << 8 | mem_read8(E, place.at + i);
  return true;
}

static void setPoints(uint32_t value) {
  if (game.isTamago)
    writeDecimal(value);
  else if (game.isMeets)
    meetsSetPoints(place.at, value);
  else
    for (int i = 0; i < 4; i++)
      mem_write8(E, place.at + i, (uint8_t)(value >> (8 * i)));
}

// The petting scene: Plus Color and Hexagontchi (petting.cpp), Tama-Go and Friends (tamago_petting.h), Meets and On (meets_petting.h).
static bool canPet() {
  if (!PETTING_FEATURE || !touchAvailable() || game.profile < 0)
    return false;
  return game.isMeets || (game.isTamago ? tamagoCanPet() : !game.isE0c6 && game.configRow == CONFIG_PLUS_COLOR);
}

void modsBegin() {
  static const BoardModsGame GAME = {hasPoints, points, setPoints, canPet, nullptr, cardModsCommand};
  boardModsBegin(&GAME);
}
