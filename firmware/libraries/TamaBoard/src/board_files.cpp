#include "board_files.h"

#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <ff.h>
#include <stdarg.h>

#include "board_games.h"
#include "board_serial.h"
#include "board_shot.h"

constexpr uint32_t PATIENCE_MS = 5000;  // the page asks no more, or reads no more: it was closed

#define TEXT_OF(x) #x
#define TEXT(x) TEXT_OF(x)
#ifdef TAMACUBE_VERSION  // tools/build.py
#define VERSION TEXT(TAMACUBE_VERSION)
#else
#define VERSION "?"
#endif
#ifdef TAMA_BOARD_LCD154  // (the web page and install.py tell the two devices' files apart by it, as in the Tamagotchi app's console.cpp)
#define BUILT_FOR " for LCD-1.54"
#else
#define BUILT_FOR ""
#endif

static bool say(const char *format, ...) {
  char line[320];
  va_list values;
  va_start(values, format);
  const int n = vsnprintf(line, sizeof line, format, values);
  va_end(values);
  return boardSerialSend((const uint8_t *)line, min<size_t>(n, sizeof line - 1));
}

void boardFilesVersion(const char *app) {
  say("[%s] TamaCube %s, built %s %s" BUILT_FOR "\n", app, VERSION, __DATE__, __TIME__);
}

// ---- the list ----------------------------------------------------------------------------------------------------------------------------
// Straight from the file system: a folder's own entries hold the sizes. Asking for each file by its name reads through its folder again, half
// a second for a folder of 70 screenshots.
constexpr int DEPTH_MAX = 8, FILES_MAX = 4000;
constexpr size_t PATH_BYTES = 512;

struct List {
  FILINFO entry;
  char path[PATH_BYTES], line[PATH_BYTES + 24];  // `path`: the card's drive in these apps, "0:", and the path
  int files;
  uint64_t bytes;
  bool reads;  // the page still takes the lines
  bool card;   // the card still answers
};

static void listFolder(List &list, size_t length, int depth) {
  FF_DIR folder;
  list.card = f_opendir(&folder, length > 2 ? list.path : "0:/") == FR_OK;
  if (!list.card)
    return;
  while (list.reads && list.card && list.files < FILES_MAX) {
    list.card = f_readdir(&folder, &list.entry) == FR_OK;
    if (!list.card || !list.entry.fname[0])
      break;
    const char *name = list.entry.fname;
    const size_t end = length + 1 + strlen(name);
    if (name[0] == '.' || !strcasecmp(name, "System Volume Information") || end >= PATH_BYTES)
      continue;
    snprintf(list.path + length, sizeof list.path - length, "/%s", name);
    const bool isFolder = list.entry.fattrib & AM_DIR;
    const unsigned long size = (unsigned long)list.entry.fsize;
    const int n = isFolder ? snprintf(list.line, sizeof list.line, "[ls] dir %s\n", list.path + 2)
                           : snprintf(list.line, sizeof list.line, "[ls] %lu %s\n", size, list.path + 2);
    list.reads = boardSerialSend((const uint8_t *)list.line, (size_t)n);
    if (isFolder && depth < DEPTH_MAX) {
      listFolder(list, end, depth + 1);
    } else if (isFolder) {
      say("[ls] TOO DEEP %s\n", list.path + 2);  // (tools/cardcopy.py)
    } else {
      list.files++;
      list.bytes += size;
    }
    list.path[length] = 0;
  }
  f_closedir(&folder);
}

// A screenshot that is still being written is finished first: half a file is no picture, and one that is open must not be deleted.
static void finishShot() {
  while (boardShotWaiting())
    boardShotStep();
}

static void listCard() {
  finishShot();
  List *list = (List *)heap_caps_calloc(1, sizeof(List), MALLOC_CAP_SPIRAM);
  if (!list || SD.cardType() == CARD_NONE) {
    say("[ls] no card\n");
  } else {
    strcpy(list->path, "0:");
    list->reads = true;
    listFolder(*list, 2, 1);
    if (!list->card)
      say("[ls] card unreadable\n[ls] no card\n");  // what came is not all of it: the page says so
    else
      say("[ls] end: %d files, %llu bytes%s\n", list->files, (unsigned long long)list->bytes, list->files >= FILES_MAX ? " (list cut)" : "");
  }
  free(list);
}

// ---- a file --------------------------------------------------------------------------------------------------------------------------------
// The page's next n. False when none comes: something else came, or nothing.
static bool askedForMore() {
  for (const uint32_t t0 = millis(); millis() - t0 < PATIENCE_MS;) {
    const int c = Serial.read();
    if (c == 'n')
      return true;
    if (c >= 0 && c != '\r' && c != '\n')
      return false;
    if (c < 0)
      delay(1);
  }
  return false;
}

static void sendFile(const String &path) {
  constexpr size_t PIECE = 4096;
  finishShot();
  File f = SD.open(path.c_str(), FILE_READ);
  uint8_t *buffer = (uint8_t *)heap_caps_malloc(PIECE, MALLOC_CAP_SPIRAM);
  if (!f || f.isDirectory() || !buffer) {
    say("[sdget] can't open %s\n", path.c_str());
  } else {
    const uint32_t size = f.size();
    uint32_t left = size, crc = 0;
    say("[sdget] ready %u\n", (unsigned)size);
    while (left && askedForMore()) {
      const size_t piece = min<size_t>(left, PIECE);
      if (f.read(buffer, piece) != piece || !boardSerialSend(buffer, piece))
        break;
      crc = esp_rom_crc32_le(crc, buffer, piece);
      left -= piece;
    }
    say("\n[sdget] %s %s: %u of %u bytes, crc %08x\n", left ? "FAILED" : "done", path.c_str(), (unsigned)(size - left), (unsigned)size, (unsigned)crc);
  }
  free(buffer);
}

// ---- the games -----------------------------------------------------------------------------------------------------------------------------
static void listGames(const BoardFilesHost &host) {
  finishShot();
  BoardRom *roms = (BoardRom *)heap_caps_malloc(BOARD_GAMES_MAX * sizeof *roms, MALLOC_CAP_SPIRAM);
  const int count = roms && SD.cardType() != CARD_NONE ? boardRomsFound(roms, BOARD_GAMES_MAX) : 0;
  bool reads = say("[roms] now playing %s\n[roms] playing file %s\n[roms] microSD: %d .bin file(s)\n", host.playing, host.path, count);
  for (int i = 0; i < count && reads; i++)
    reads = say("[roms]   %s -> %s [%s]\n", roms[i].path, roms[i].title, roms[i].device);
  for (int i = 0; i < count && reads; i++) {
    if (roms[i].folder)
      reads = say("[family] %s = %s\n", roms[i].path, roms[i].folder);
  }
  free(roms);
  char app[BOARD_PATH_BYTES + 24];
  for (int i = 0; i < 3 && reads && SD.cardType() != CARD_NONE; i++) {
    if (boardAppRomLine(i, app, sizeof app))
      reads = say("%s", app);
  }
  if (reads && SD.cardType() != CARD_NONE)
    boardScanCard([](const BoardFile &f, void *) { return say("[card]   %s %u\n", f.path, (unsigned)f.size); }, nullptr);
}

// ---- changing the card -----------------------------------------------------------------------------------------------------------------------
// The card's own folder stays out of reach, and so does a path that climbs out.
static bool mayTouch(const String &path) {
  return path.length() > 1 && path[0] == '/' && path.indexOf("..") < 0 && !path.startsWith("/System Volume Information");
}

static bool isPlayed(const String &path, const BoardFilesHost &host) {
  return host.path[0] && path.equalsIgnoreCase(host.path);
}

// The Tamagotchi app keeps a note of what each ROM on the card is (its romcard.cpp): another one may be in its place now.
static void forgetRoms(const String &path, const BoardFilesHost &host) {
  if (boardRomEnding(path.c_str()) && host.prefs.isKey("romlist"))
    host.prefs.remove("romlist");
}

static void makeFolders(const String &path) {  // "/a/b/c": /a, /a/b, /a/b/c
  for (int i = 1; i <= (int)path.length(); i++) {
    if (i == (int)path.length() || path[i] == '/') {
      const String part = path.substring(0, i);
      if (!SD.exists(part.c_str()))
        SD.mkdir(part.c_str());
    }
  }
}

static bool receiveFile(const String &rest, const BoardFilesHost &host) {
  constexpr size_t PIECE = 4096;
  const int comma = rest.lastIndexOf(',');
  const uint32_t size = comma > 0 ? (uint32_t)strtoul(rest.c_str() + comma + 1, nullptr, 10) : 0;
  const String path = rest.substring(0, max(comma, 0));
  if (!size && path.length() > 2 && path.endsWith("/") && mayTouch(path)) {
    const String folder = path.substring(0, path.length() - 1);
    makeFolders(folder);
    say("[sdput] ready\n[sdput] %s %s: 0 of 0 bytes, crc 00000000, 0 ms\n", SD.exists(folder.c_str()) ? "done" : "FAILED", path.c_str());
    return true;
  }
  if (!size || path.endsWith("/") || !mayTouch(path)) {
    say("[sdput] usage: F/path,bytes (got '%s')\n", rest.c_str());
    return false;
  }
  if (isPlayed(path, host)) {
    say("[sdput] that ROM is the one running\n");
    return false;
  }
  finishShot();
  forgetRoms(path, host);
  uint8_t *buffer = (uint8_t *)heap_caps_malloc(PIECE, MALLOC_CAP_SPIRAM);
  SD.remove(path.c_str());
  File f = buffer ? SD.open(path.c_str(), FILE_WRITE, true) : File();  // true: with its folders
  if (!f) {
    say("[sdput] %s\n", buffer ? "can't create the file" : "no memory");
    free(buffer);
    return true;
  }
  uint32_t left = size, crc = 0;
  const uint32_t t0 = millis();
  bool ok = say("[sdput] ready\n");
  Serial.setTimeout(PATIENCE_MS);
  while (ok && left) {
    const size_t piece = min<size_t>(left, PIECE);
    ok = Serial.readBytes(buffer, piece) == piece && f.write(buffer, piece) == piece;
    if (!ok)
      break;
    crc = esp_rom_crc32_le(crc, buffer, piece);
    left -= piece;
    ok = boardSerialSend((const uint8_t *)".", 1);  // the page waits for it before it sends more
  }
  Serial.setTimeout(1000);
  f.close();
  free(buffer);
  if (!ok) {
    for (const uint32_t stopped = millis(); millis() - stopped < 1500; delay(5)) {  // what is still on its way must not be read as commands
      while (Serial.available())
        Serial.read();
    }
    SD.remove(path.c_str());  // part of a game is no game
  }
  say("[sdput] %s %s: %u of %u bytes, crc %08x, %u ms\n", ok ? "done" : "FAILED", path.c_str(), (unsigned)(size - left), (unsigned)size, (unsigned)crc,
      (unsigned)(millis() - t0));
  return true;
}

static bool deleteFile(const String &path, const BoardFilesHost &host) {
  if (!mayTouch(path) || isPlayed(path, host)) {
    say(mayTouch(path) ? "[sdrm] that ROM is the one running\n" : "[sdrm] usage: E/path, a file or an empty folder (got '%s')\n", path.c_str());
    return false;
  }
  finishShot();
  forgetRoms(path, host);
  File target = SD.open(path.c_str());
  const bool isFolder = target && target.isDirectory();
  if (target)
    target.close();
  if (isFolder)
    say("[sdrm] %s folder %s\n", SD.rmdir(path.c_str()) ? "deleted" : "FAILED to delete (is it empty?)", path.c_str());
  else
    say("[sdrm] %s %s\n", SD.remove(path.c_str()) ? "deleted" : "FAILED to delete", path.c_str());
  return true;
}

static bool moveFile(const String &rest, const BoardFilesHost &host) {
  const int split = rest.indexOf(",/");  // the second path starts after the comma
  const String from = rest.substring(0, max(split, 0)), to = rest.substring(split + 1);
  if (split < 2 || !mayTouch(from) || !mayTouch(to) || to.endsWith("/") || from == to) {
    say("[sdmv] usage: m/from,/to (got '%s')\n", rest.c_str());
    return false;
  }
  if (isPlayed(from, host)) {
    say("[sdmv] that ROM is the one running\n");
    return false;
  }
  finishShot();
  if (!SD.exists(from.c_str())) {
    say("[sdmv] not on the card: %s\n", from.c_str());
    return false;
  }
  if (SD.exists(to.c_str())) {
    say("[sdmv] already there: %s\n", to.c_str());
    return false;
  }
  forgetRoms(from, host);
  forgetRoms(to, host);
  if (to.lastIndexOf('/') > 0)
    makeFolders(to.substring(0, to.lastIndexOf('/')));
  say("[sdmv] %s %s -> %s\n", SD.rename(from.c_str(), to.c_str()) ? "moved" : "FAILED to move", from.c_str(), to.c_str());
  return true;
}

// ---- the page's commands -----------------------------------------------------------------------------------------------------------------------
bool boardFilesCommand(char command, const String &rest, const BoardFilesHost &host, bool *changed) {
  *changed = false;
  if (command == 'J' && !rest.length())
    listGames(host);
  else if (command == 'l' && !rest.length())
    listCard();
  else if (rest[0] != '/')  // (the apps have other commands by these letters)
    return false;
  else if (command == 'f')
    sendFile(rest);
  else if (command == 'F')
    *changed = receiveFile(rest, host);
  else if (command == 'E')
    *changed = deleteFile(rest, host);
  else if (command == 'm')
    *changed = moveFile(rest, host);
  else
    return false;
  return true;
}
