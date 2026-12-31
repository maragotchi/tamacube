#include "card_mods.h"

#include <SD.h>
#include <board_serial.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>

#include "app.h"
#include "buttons.h"
#include "crash_log.h"
#include "display.h"
#include "ui.h"
#include "core_exports.h"
#include "game.h"
#include "lifecycle.h"
#include "romcard.h"

constexpr const char *FOLDER = "/mods", *COPIES = "/mods/backup";
constexpr const char *ON_KEY = "cmods", *RUNNING_KEY = "cmrun", *CRASH_KEY = "cmoff";
// A mod that costs more than SMALL_COST only goes in when this much stays free: after a start the largest games need 1.3 MB more before
// their menu is open (m!x, measured 14 December).
constexpr uint32_t SMALL_COST = 32 * 1024, FREE_AFTER = 1600 * 1024;
constexpr uint32_t COPY_PIECE = 32 * 1024;

// The switches: which files are on, by name and content. A file replaced by another one of the same name is off until switched on again.
struct Switched {
  uint32_t file, id;
};
static Switched switched[CARD_MODS_MAX];
static int switchedCount = -1;  // -1: not read yet

// In the running game: the file as read (its tables and data are used in place).
struct InUse {
  uint32_t id;
  uint8_t *file;
  const uint8_t *data;
  ModMatch match;
  char name[28];
};
static InUse inUse[CARD_MODS_MAX];
static int inUseCount = 0;
static uint32_t inUseCost = 0, freeAtStart = 0;
static uint8_t *cardPage = nullptr, *cleanPage = nullptr;  // 4 KB each, only with a mod in the game
static bool changedSince = false;
static struct {
  uint32_t id;
  ModFit why;
} refused[CARD_MODS_MAX];  // switched on, for this game, and not in it
static int refusedCount = 0;

// Switched off after a crash, by content: kept until the player switches them on again, the oldest forgotten first.
static uint32_t crashed[CARD_MODS_MAX];
static int crashedCount = -1;  // -1: not read yet
static bool crashedNow = false;  // at this start
static char crashedWith[240];

static CardMod *mods = nullptr;  // the list, in PSRAM
static int modCount = 0;

static uint32_t nameCrc(const char *file) {
  return modCrc(0, (const uint8_t *)file, strlen(file));
}

static void readSwitches() {
  if (switchedCount >= 0)
    return;
  const size_t n = prefs.isKey(ON_KEY) ? prefs.getBytes(ON_KEY, switched, sizeof switched) : 0;
  switchedCount = n % sizeof(Switched) ? 0 : (int)(n / sizeof(Switched));
}
static bool isOn(uint32_t file, uint32_t id) {
  for (int i = 0; i < switchedCount; i++)
    if (switched[i].file == file && switched[i].id == id)
      return true;
  return false;
}
// Of a mod in the running game: switched off, it is only there until the game starts again.
static bool staysIn(uint32_t id) {
  for (int i = 0; i < switchedCount; i++)
    if (switched[i].id == id)
      return true;
  return false;
}
static void writeSwitches() {
  if (switchedCount)
    prefs.putBytes(ON_KEY, switched, switchedCount * sizeof(Switched));
  else if (prefs.isKey(ON_KEY))
    prefs.remove(ON_KEY);
}
static void setSwitch(uint32_t file, uint32_t id, bool on) {
  int kept = 0;
  for (int i = 0; i < switchedCount; i++)
    if (switched[i].file != file)
      switched[kept++] = switched[i];
  switchedCount = kept;
  if (on && switchedCount < CARD_MODS_MAX)
    switched[switchedCount++] = {file, id};
  writeSwitches();
}

static void readCrashed() {
  if (crashedCount >= 0)
    return;
  const size_t n = prefs.isKey(CRASH_KEY) ? prefs.getBytes(CRASH_KEY, crashed, sizeof crashed) : 0;
  crashedCount = n % sizeof crashed[0] ? 0 : (int)(n / sizeof crashed[0]);
}
static bool hasCrashed(uint32_t id) {
  readCrashed();
  for (int i = 0; i < crashedCount; i++)
    if (crashed[i] == id)
      return true;
  return false;
}
static void setCrashed(uint32_t id, bool on) {
  if (hasCrashed(id) == on)
    return;
  int kept = 0;
  const int from = on && crashedCount == CARD_MODS_MAX ? 1 : 0;
  for (int i = from; i < crashedCount; i++)
    if (crashed[i] != id)
      crashed[kept++] = crashed[i];
  if (on)
    crashed[kept++] = id;
  crashedCount = kept;
  if (kept)
    prefs.putBytes(CRASH_KEY, crashed, kept * sizeof crashed[0]);
  else
    prefs.remove(CRASH_KEY);
}

// ---- the running game ------------------------------------------------------------------------------------------------------------------------

static bool pagedPiece(int piece) {
  return romPagedGranule(piece) != nullptr;
}
static const uint8_t *originalPage(uint32_t offset) {
  for (int i = 0; i < inUseCount; i++)
    if (modTouchesPage(inUse[i].match, offset))
      return cardPage && romReadStored(offset, cardPage) ? cardPage : nullptr;
  return nullptr;
}
static bool gameTakesMods() {
  return game.profile >= 0 && romOnCard() && !game.isTamago && !game.isE0c6 && modGameSupported(ROM_PROFILES[game.profile].device);
}
static ModGame loadedGame() {
  ModGame g = {E->ovl, ROM_PROFILES[game.profile].device, MOD_PIECE * MOD_PIECES, rom_ff_page, nullptr, nullptr, pagedPiece, originalPage};
  romSpareBounds(&g.roLo, &g.roHi);
  return g;
}

static uint8_t *take(uint32_t bytes) {
  return (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
}
static void give(uint8_t *p) {
  heap_caps_free(p);
}

// Reads a mod file whole into memory of its own and looks through it. nullptr: not one, damaged, or no memory.
static uint8_t *readMod(const char *path, uint32_t *bytes, ModHeader *h, uint8_t sha[32]) {
  File f = SD.open(path, FILE_READ);
  const uint32_t n = f && !f.isDirectory() ? f.size() : 0;
  *bytes = n;
  uint8_t *all = n > MOD_HEADER_BYTES && n <= MOD_HEAD_MAX + MOD_BUDGET ? take(n) : nullptr;
  const bool read = all && f.read(all, n) == n;
  if (f)
    f.close();
  if (read && modParse(all, min<uint32_t>(n, MOD_HEAD_MAX), n, h) && modCrc(0, all + h->headBytes, h->bodyBytes - h->headBytes) == h->dataCrc) {
    mbedtls_sha256(all, n, sha, 0);
    return all;
  }
  if (all)
    give(all);
  return nullptr;
}

// Calls `each` for the mod files in /mods, at most CARD_MODS_MAX.
template <class F>
static void forModFiles(F each) {
  File dir = SD.open(FOLDER);
  if (!dir || !dir.isDirectory())
    return;
  int n = 0;
  while (n < CARD_MODS_MAX) {
    bool isDir = false;
    const String path = dir.getNextFileName(&isDir);
    if (!path.length())
      break;
    String lower = path;
    lower.toLowerCase();
    if (isDir || !lower.endsWith(".tmod") || path.indexOf("/.") >= 0 || path.length() >= sizeof CardMod::file)
      continue;
    n++;
    each(path.c_str());
  }
  dir.close();
}

static uint32_t idOf(const uint8_t sha[32]) {
  return modU32(sha);
}

static uint32_t setOfMods() {  // what the game's saved moment was made with: 0 without mods
  uint32_t sum = 0;
  for (int i = 0; i < inUseCount; i++)
    sum += inUse[i].id * 31 + 1;
  return sum;
}
static const char *setKey() {
  static char key[12];
  snprintf(key, sizeof key, "ms%08x", (unsigned)game.hash);
  return key;
}

// The game's file as it is, before the first mod goes into it: /mods/backup/<name> (<mark of its path>).bin.
static bool copyGame() {
  char to[BOARD_BESIDE_BYTES];
  const char *slash = strrchr(game.path, '/'), *name = slash ? slash + 1 : game.path;
  int stem = strlen(name);
  if (stem > 4 && !strcasecmp(name + stem - 4, ".bin"))
    stem -= 4;
  snprintf(to, sizeof to, "%s/%.*s (%04x).bin", COPIES, stem, name, (unsigned)(game.hash & 0xFFFF));  // its path's mark: another folder may have a game of this name
  const uint32_t t0 = millis();
  File from = SD.open(game.path, FILE_READ);
  const uint32_t size = from ? from.size() : 0;
  String part = String(to) + ".part";  // under its own name only once it is whole: a copy from before stays until then
  SD.remove(part.c_str());
  File out = size ? SD.open(part.c_str(), FILE_WRITE, true) : File();
  uint8_t *piece = (uint8_t *)heap_caps_malloc(COPY_PIECE, MALLOC_CAP_SPIRAM);
  bool ok = out && piece;
  for (uint32_t done = 0; ok && done < size;) {
    const uint32_t n = min(size - done, COPY_PIECE);
    ok = from.read(piece, n) == n && out.write(piece, n) == n;
    done += n;
  }
  heap_caps_free(piece);
  if (from)
    from.close();
  if (out)
    out.close();
  if (ok) {
    File written = SD.open(part.c_str(), FILE_READ);
    ok = written && written.size() == size;
    if (written)
      written.close();
  }
  if (ok) {
    SD.remove(to);
    ok = SD.rename(part.c_str(), to);
  } else {
    SD.remove(part.c_str());
  }
  Serial.printf("[mods] copy of the game before its first mod: %s, %u bytes, %s, %u ms\n", to, (unsigned)size, ok ? "ok" : "FAILED", (unsigned)(millis() - t0));
  return ok;
}

static void refuse(uint32_t id, const char *path, ModFit why) {
  static const char *const WHY[] = {"", "not for this game", "clashes", "would change the save area", "no room", "damaged", "no copy of the game could be made"};
  Serial.printf("[mods] %s: left out, %s\n", path, WHY[why]);
  if (refusedCount < CARD_MODS_MAX)
    refused[refusedCount++] = {id, why};
}

static void putIn(const char *path, bool crashed, uint32_t setBefore) {
  const uint32_t file = nameCrc(path);
  bool named = false;
  for (int i = 0; i < switchedCount; i++)
    named |= switched[i].file == file;
  if (!named)
    return;
  uint32_t bytes;
  ModHeader h;
  uint8_t sha[32];
  uint8_t *all = readMod(path, &bytes, &h, sha);
  if (!all)
    return refuse(0, path, MOD_BROKEN);
  const uint32_t id = idOf(sha);
  if (!isOn(file, id)) {
    Serial.printf("[mods] %s: another file than the one switched on: off\n", path);
    give(all);
    return;
  }
  const ModGame g = loadedGame();
  InUse m = {id, all, nullptr, {}, ""};
  strlcpy(m.name, h.name, sizeof m.name);
  ModFit fit = modMatch(all, h, g, &m.match);
  if (fit == MOD_OTHER_GAME) {
    give(all);
    return;
  }
  if (crashed) {
    setSwitch(file, id, false);
    setCrashed(id, true);
    crashedNow = true;
    const size_t n = strlen(crashedWith);
    snprintf(crashedWith + n, sizeof crashedWith - n, "%s%s %s (%u)", n ? ", " : "", h.name, h.version, (unsigned)id);
    Serial.printf("[mods] %s: switched off, the device crashed with it\n", path);
    give(all);
    return;
  }
  for (int i = 0; i < inUseCount && fit == MOD_FITS; i++)
    if (modOverlap(m.match, inUse[i].match))
      fit = MOD_CLASHES;
  // The whole file stays in memory, other versions' data too: that is what it costs.
  const uint32_t cost = bytes + m.match.newPieces * MOD_PIECE;
  if (fit == MOD_FITS && (inUseCost + cost > MOD_BUDGET + MOD_HEAD_MAX || (cost > SMALL_COST && freeAtStart < inUseCost + cost + FREE_AFTER)))
    fit = MOD_NO_ROOM;
  if (fit == MOD_FITS && !cardPage) {
    cardPage = take(4096);
    cleanPage = take(4096);
    if (!cardPage || !cleanPage)
      fit = MOD_NO_ROOM;
  }
  if (fit == MOD_FITS && !inUseCount && !setBefore && !copyGame())
    fit = MOD_NO_COPY;
  m.data = all + m.match.dataAt;
  if (fit == MOD_FITS && !modApply(g, m.match, m.data, take, give))
    fit = MOD_NO_ROOM;
  if (fit != MOD_FITS) {
    give(all);
    return refuse(id, path, fit);
  }
  inUse[inUseCount++] = m;
  inUseCost += cost;
  Serial.printf("[mods] %s: in the game (%u bytes changed, %u KB of memory)\n", path, (unsigned)m.match.dataBytes, (unsigned)(cost / 1024));
}

void cardModsStart() {
  readSwitches();
  // Mods were in the game that ran, and the chip came back from a crash (a panic or one of its watchdogs).
  const esp_reset_reason_t reason = esp_reset_reason();
  const bool ran = prefs.getBool(RUNNING_KEY, false);
  const bool crashed = ran && (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT);
  if (gameTakesMods()) {
    freeAtStart = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const uint32_t before = prefs.getUInt(setKey(), 0);
    if (switchedCount)
      forModFiles([&](const char *path) { putIn(path, crashed, before); });
    const uint32_t now = setOfMods();
    changedSince = now != before;
    if (changedSince && now)
      prefs.putUInt(setKey(), now);
    else if (changedSince)
      prefs.remove(setKey());
  }
  if (ran != (inUseCount > 0)) {
    if (inUseCount)
      prefs.putBool(RUNNING_KEY, true);
    else
      prefs.remove(RUNNING_KEY);
  }
}

bool cardModsChanged() {
  return changedSince;
}

const uint8_t *cardModsPage(size_t offset, const uint8_t *page) {
  bool copied = false;
  for (int i = 0; i < inUseCount; i++) {
    if (!modTouchesPage(inUse[i].match, (uint32_t)offset))
      continue;
    if (!copied) {
      if (!romReadStored(offset, cardPage))
        return nullptr;
      memcpy(cleanPage, page, 4096);
      copied = true;
    }
    modCleanPage(inUse[i].match, inUse[i].data, (uint32_t)offset, cardPage, cleanPage);
  }
  return copied ? cleanPage : page;
}

// ---- the list and the switches ------------------------------------------------------------------------------------------------------------------

int cardModsList() {
  modCount = 0;
  if (!gameTakesMods() && !romOnCard())
    return 0;  // the card is only there while a game runs from it
  if (!mods && !(mods = (CardMod *)heap_caps_calloc(CARD_MODS_MAX, sizeof(CardMod), MALLOC_CAP_SPIRAM)))
    return 0;
  readSwitches();
  const bool takes = gameTakesMods();
  forModFiles([&](const char *path) {
    CardMod &m = mods[modCount++];
    m = {};
    strlcpy(m.file, path, sizeof m.file);
    ModHeader h;
    uint8_t *all = readMod(path, &m.bytes, &h, m.sha);
    if (!all) {
      const char *slash = strrchr(path, '/');
      strlcpy(m.name, slash + 1, sizeof m.name);
      m.fit = MOD_BROKEN;
      return;
    }
    memcpy(m.name, h.name, sizeof m.name);
    memcpy(m.author, h.author, sizeof m.author);
    memcpy(m.about, h.about, sizeof m.about);
    memcpy(m.version, h.version, sizeof m.version);
    m.id = idOf(m.sha);
    m.on = isOn(nameCrc(path), m.id);
    m.crashed = !m.on && hasCrashed(m.id);
    m.fit = MOD_OTHER_GAME;
    ModMatch match = {};
    if (takes)
      m.fit = modMatch(all, h, loadedGame(), &match);
    m.cost = m.bytes + match.newPieces * MOD_PIECE;
    for (int i = 0; i < inUseCount; i++) {
      if (inUse[i].id == m.id) {
        m.inUse = true;
        m.cost = m.bytes + inUse[i].match.newPieces * MOD_PIECE;  // (its pieces are there already, and not counted now)
      } else if (m.fit == MOD_FITS && staysIn(inUse[i].id) && modOverlap(match, inUse[i].match)) {
        m.fit = MOD_CLASHES;
        strlcpy(m.clash, inUse[i].name, sizeof m.clash);
      }
    }
    for (int i = 0; i < refusedCount; i++)
      if (refused[i].id == m.id && !(refused[i].why == MOD_CLASHES && takes))  // (a clash was looked at just now: the other one may be off since)
        m.fit = refused[i].why;
    give(all);
  });
  // A switch whose file is gone is taken off, also with a full list: eight mods exchanged for eight others left no place for the new ones.
  int kept = 0;
  for (int i = 0; i < switchedCount; i++) {
    bool there = false;
    for (int k = 0; k < modCount; k++)
      there |= nameCrc(mods[k].file) == switched[i].file;
    if (there)
      switched[kept++] = switched[i];
  }
  if (kept != switchedCount) {
    switchedCount = kept;
    writeSwitches();
  }
  return modCount;
}

const CardMod *cardModAt(int i) {
  return mods && i >= 0 && i < modCount ? &mods[i] : nullptr;
}

const char *cardModProblem(const CardMod &m) {
  switch (m.fit) {
    case MOD_OTHER_GAME: return "Not for this game.";
    case MOD_CLASHES: {
      static char text[48];
      snprintf(text, sizeof text, "Clashes with %s.", m.clash);
      return m.clash[0] ? text : "Clashes with a patch or download in this game.";
    }
    case MOD_SAVE_AREA: return "It would change where the game saves.";
    case MOD_NO_ROOM: return "Not enough room, switch another mod off first.";
    case MOD_BROKEN: return "This file is damaged.";
    case MOD_NO_COPY: return "No copy of the game could be made: is the card full?";
    default: return nullptr;
  }
}

const char *cardModSwitch(int i, bool on) {
  if (!cardModAt(i))
    return "This mod is not on the card any more.";
  CardMod &m = mods[i];
  if (on == m.on)
    return nullptr;
  if (on) {
    if (m.fit == MOD_NO_ROOM || m.fit == MOD_NO_COPY)
      m.fit = MOD_FITS;  // that was at the last start
    if (m.fit != MOD_FITS && m.fit != MOD_OTHER_GAME)  // (for another game: it waits for that one)
      return cardModProblem(m);
    uint32_t cost = m.cost, count = 0;
    for (int k = 0; k < modCount; k++)
      if (mods[k].on && (count++, mods[k].fit == MOD_FITS))
        cost += mods[k].cost;
    if (m.fit == MOD_FITS && (cost > MOD_BUDGET + MOD_HEAD_MAX || (m.cost > SMALL_COST && freeAtStart < cost + FREE_AFTER)))
      return cost > m.cost ? "Not enough room, switch another mod off first." : "Too big for this game.";
  }
  setSwitch(nameCrc(m.file), m.id, on);
  m.on = on;
  if (on) {
    setCrashed(m.id, false);
    m.crashed = false;
  }
  for (int k = 0; k < refusedCount; k++)
    if (refused[k].id == m.id)
      refused[k].id = 0;
  Serial.printf("[mods] %s: switched %s\n", m.file, on ? "on" : "off");
  cardModsList();  // another one may clash with it now, or no longer
  return nullptr;
}

bool cardModsRestartWanted() {
  readSwitches();
  for (int i = 0; i < inUseCount; i++) {
    bool on = false;
    for (int k = 0; k < switchedCount; k++)
      on |= switched[k].id == inUse[i].id;
    if (!on)
      return true;
  }
  for (int i = 0; i < modCount; i++) {
    if (!mods[i].on || mods[i].inUse || mods[i].fit != MOD_FITS)
      continue;
    return true;
  }
  return false;
}

void cardModsRestart() {
  Serial.println("[mods] the game starts again with its mods as they are switched now");
  SwitchRequest request = {SWITCH_ROM, ""};
  strlcpy(request.path, game.path, sizeof request.path);
  lifecycleSwitch(request);
}

const char *cardModsCrashedWith() {
  return crashedWith;
}

void cardModsCrashMessage() {
  constexpr uint32_t SHOWN_MS = 60000;  // with nobody there the game goes on: its time stands still behind this
  if (!crashedNow)
    return;
  crashedNow = false;
  boardLoadingForget();  // (its task must not draw over this)
  gfx->fillScreen(RGB565_BLACK);
  char error[48] = "";
  if (crashLogError())
    snprintf(error, sizeof error, "Error: %s", crashLogError());
  // Not which ones: the Mods page has a note at each.
  if (!uiNotice("Your device crashed", "Mods have been disabled\nto protect your save.", error, crashLogSaved() ? "Saved in crashlog.txt on the card." : nullptr, "continue", true))
    return;
  Serial.println("[mods] the message about the crash is on the screen: a key, or a minute");
  const uint32_t start = millis();
  bool released = false;  // a key that is held since the start does not count
  while (millis() - start < SHOWN_MS) {
    const bool down = buttonsNow() != 0;
    if (released && down)
      break;
    released |= !down;
    delay(20);
  }
  while (buttonsNow() && millis() - start < SHOWN_MS + 3000)  // the game must not get this press
    delay(20);
  Serial.println("[mods] the message is gone");
  gfx->fillScreen(RGB565_BLACK);
}

// ---- the web page -------------------------------------------------------------------------------------------------------------------------

//   *3            the list, a line for each file: [mod] id=1 on=0 used=0 fit=1 crash=0 bytes=900 sha=... /mods/x.tmod|name|author|version|about|name of the mod it clashes with
//   *41<id> *40<id>  switches one on, off: [mod] <id> on   or   [mod] <id> no: why
//   *5            starts the game again when its mods were switched
// An answer goes out whole: a plain print loses what the USB buffer has no room for just then (board_serial.h).
template <class... A>
static void answer(const char *format, A... a) {
  char line[400];
  const int n = snprintf(line, sizeof line, format, a...);
  boardSerialSend((const uint8_t *)line, min<size_t>(n, sizeof line - 1));
}

bool cardModsCommand(const char *rest) {
#ifdef TAMA_CRASH_TEST  // only in a build made to try the crash rule out
  if (rest[0] == '9')
    abort();
#endif
  if (rest[0] == '3' && !rest[1]) {  // (*30 to *33 are the Replay mod's: board_mods.h)
    const int n = cardModsList();
    for (int i = 0; i < n; i++) {
      const CardMod &m = mods[i];
      char sha[65];
      for (int k = 0; k < 32; k++)
        snprintf(sha + 2 * k, 3, "%02x", m.sha[k]);
      answer("[mod] id=%u on=%d used=%d fit=%d crash=%d bytes=%u sha=%s %s|%s|%s|%s|%s|%s\n", (unsigned)m.id, m.on, m.inUse, m.fit, m.crashed, (unsigned)m.bytes, sha, m.file,
                    m.name, m.author, m.version, m.about, m.clash);
    }
    answer("[mod] end: %d, restart=%d\n", gameTakesMods() ? n : -1, cardModsRestartWanted());  // -1: this game takes none
    return true;
  }
  if (rest[0] == '4' && (rest[1] == '0' || rest[1] == '1')) {
    const uint32_t id = strtoul(rest + 2, nullptr, 10);
    const int n = cardModsList();
    const char *why = "This mod is not on the card any more.";
    for (int i = 0; i < n; i++)
      if (mods[i].id == id && id)
        why = cardModSwitch(i, rest[1] == '1');
    if (why)
      answer("[mod] %u no: %s\n", (unsigned)id, why);
    else
      answer("[mod] %u %s, restart=%d\n", (unsigned)id, rest[1] == '1' ? "on" : "off", cardModsRestartWanted());
    return true;
  }
  if (rest[0] == '5') {
    cardModsList();
    const bool wanted = cardModsRestartWanted();
    answer("[mod] restart=%d\n", wanted);
    Serial.flush();
    if (wanted)
      cardModsRestart();
    return true;
  }
  return false;
}
