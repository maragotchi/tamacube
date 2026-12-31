#include "board_shot.h"

#include <Arduino.h>
#include <SD.h>
#include <dirent.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>

#include "board_games.h"
#include "png_writer.h"

constexpr int PICTURE = 128, SCALE = 3, SIZE = PICTURE * SCALE;
constexpr size_t PACKED_BYTES = 16384, ROW_ROOM = 4096;  // a row packs into 1.3 KB at most
constexpr int64_t STEP_US = 2000;
constexpr const char *FOLDER = "/screenshots";

struct Shot {
  uint16_t picture[PICTURE * PICTURE];
  uint8_t row[SIZE * 3], rows[PNG_ROW_BYTES(SIZE)], packed[PACKED_BYTES];
  char game[24], path[56];
  PngWriter png;
  int done;  // rows written, -1: not opened yet
  uint32_t startedMs;
};
static Shot *shot = nullptr;  // in PSRAM, from the first screenshot on
static File out;
static volatile bool waiting = false;

static uint32_t crc(uint32_t before, const uint8_t *data, size_t n) {
  return esp_rom_crc32_le(before, data, (uint32_t)n);
}

bool boardShotWaiting() {
  return waiting;
}

bool boardShotTake(const char *game, const uint16_t *picture) {
  if (waiting)
    return false;
  if (!shot)
    shot = (Shot *)heap_caps_calloc(1, sizeof *shot, MALLOC_CAP_SPIRAM);
  if (!shot)
    return false;
  memcpy(shot->picture, picture, sizeof shot->picture);
  strlcpy(shot->game, game, sizeof shot->game);
  shot->done = -1;
  shot->startedMs = millis();
  waiting = true;
  return true;
}

static char numbered[sizeof shot->game] = "";  // the game whose highest number in the folder is known
static unsigned lastNumber = 0;

// Finds that number by reading through the folder's names until `until`; asking the card for one number after the other took a look through
// the whole folder for each. False: more names to read.
static bool findNumber(const char *game, int64_t until) {
  static DIR *folder = nullptr;
  if (!strcmp(game, numbered))
    return true;
  if (!folder) {
    lastNumber = 0;
    folder = opendir(BOARD_SD_MOUNT "/screenshots");
  }
  const size_t length = strlen(game);
  for (const struct dirent *e; folder && esp_timer_get_time() < until;) {
    e = readdir(folder);
    if (!e) {
      closedir(folder);
      folder = nullptr;
    } else if (!strncasecmp(e->d_name, game, length) && e->d_name[length] == '_') {
      lastNumber = max(lastNumber, (unsigned)strtoul(e->d_name + length + 1, nullptr, 10));
    }
  }
  if (folder)
    return false;
  strlcpy(numbered, game, sizeof numbered);
  return true;
}

int boardShotOpen(File *file, char *path, size_t size, const char *game, const char *ending, int64_t until) {
  if (!findNumber(game, until))
    return 0;
  if (!lastNumber && !SD.exists(FOLDER))
    SD.mkdir(FOLDER);
  do
    snprintf(path, size, "%s/%s_%04u.%s", FOLDER, game, ++lastNumber, ending);
  while (lastNumber < 9999 && SD.exists(path));
  *file = SD.open(path, FILE_WRITE);
  return *file ? 1 : -1;
}

static bool begin() {
  uint8_t head[33];
  const size_t n = pngHeader(head, SIZE, SIZE, crc);
  pngBegin(&shot->png, SIZE, shot->rows, shot->packed, PACKED_BYTES);
  return out && out.write(head, n) == n;
}

static bool writePacked() {  // what the PNG writer has so far, as a chunk of the file
  PngWriter &p = shot->png;
  uint8_t head[8], tail[4];
  pngChunkHead(head, "IDAT", p.outLen);
  const uint32_t sum = pngChunkCrc("IDAT", p.out, p.outLen, crc);
  for (int i = 0; i < 4; i++)
    tail[i] = (uint8_t)(sum >> (24 - 8 * i));
  const bool ok = out.write(head, 8) == 8 && out.write(p.out, p.outLen) == p.outLen && out.write(tail, 4) == 4;
  p.outLen = 0;
  return ok;
}

static void addRow(int y) {
  const uint16_t *from = shot->picture + (size_t)y * PICTURE;
  uint8_t *to = shot->row;
  for (int x = 0; x < PICTURE; x++) {
    const uint16_t c = from[x];
    const uint8_t r = c >> 11, g = c >> 5 & 63, b = c & 31;
    for (int k = 0; k < SCALE; k++) {
      *to++ = (uint8_t)(r << 3 | r >> 2);
      *to++ = (uint8_t)(g << 2 | g >> 4);
      *to++ = (uint8_t)(b << 3 | b >> 2);
    }
  }
  for (int k = 0; k < SCALE; k++)
    pngAddRow(&shot->png, shot->row);
}

void boardShotStep() {
  if (!waiting)
    return;
  const int64_t until = esp_timer_get_time() + STEP_US;
  bool ok = true;
  if (shot->done < 0) {
    const int opened = boardShotOpen(&out, shot->path, sizeof shot->path, shot->game, "png", until);
    if (!opened)
      return;
    ok = opened > 0 && begin();
    shot->done = 0;
  }
  for (; ok && shot->done < PICTURE && esp_timer_get_time() < until; shot->done++) {
    addRow(shot->done);
    if (shot->png.outLen > PACKED_BYTES - SCALE * ROW_ROOM)
      ok = writePacked();
  }
  if (ok && shot->done < PICTURE)
    return;
  if (ok) {
    pngFinish(&shot->png);
    ok = writePacked() && out.write(PNG_IEND, sizeof PNG_IEND) == sizeof PNG_IEND;
  }
  if (out)
    out.close();
  Serial.printf("[shake] screenshot %s %s (in %lu ms)\n", ok ? "saved" : "NOT saved, the card failed:", shot->path, (unsigned long)(millis() - shot->startedMs));  // (the web app's screenshots page reads it)
  waiting = false;
}
