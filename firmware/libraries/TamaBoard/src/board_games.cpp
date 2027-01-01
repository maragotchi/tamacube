#include "board_games.h"

#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <ff.h>

constexpr const char *CARD_DRIVE = "0:";  // the card to the file system: its only drive

// The bytes of a file on the card, a few here and there: opened with one walk along its path, where the SD library's open takes three.
class CardBytes {
public:
  explicit CardBytes(const char *path) {
    char full[BOARD_BESIDE_BYTES + 2];
    snprintf(full, sizeof full, "%s%s", CARD_DRIVE, path);
    file = (FIL *)heap_caps_malloc(sizeof(FIL), MALLOC_CAP_SPIRAM);
    if (!file)  // a board without PSRAM
      file = (FIL *)malloc(sizeof(FIL));
    if (file && f_open(file, full, FA_READ) != FR_OK) {
      free(file);
      file = nullptr;
    }
  }
  ~CardBytes() {
    if (file)
      f_close(file);
    free(file);
  }
  CardBytes(const CardBytes &) = delete;
  CardBytes &operator=(const CardBytes &) = delete;
  bool read(uint32_t at, void *out, size_t n) {
    UINT got = 0;
    return file && f_lseek(file, at) == FR_OK && f_read(file, out, n, &got) == FR_OK && got == n;
  }

private:
  FIL *file;
};

// Which handheld a ROM image is: its reset vector, read from the image's vector table. The titles, vectors and their order are the
// Tamagotchi app's ROM_PROFILES (firmware/tama/src/app/romcard.cpp): a row added there is added here.
struct KnownRom {
  const char *title, *device;  // `device`: the Tamagotchi app's emulator profile, which the web page goes by
  uint32_t resetVector;
  uint32_t vectorOffset;  // where the vector table sits in the file
};
static const KnownRom KNOWN_ROMS[] = {
    {"P's", "ps", 0x024FDFE6u, 0x400000},
    {"iD L", "idl", 0x024CA8FEu, 0x400000},
    {"iD L E", "idl", 0x024CAA72u, 0x400000},  // the English one
    {"iD L 15th", "idl-15", 0x024BD18Au, 0x400000},
    {"Spacey", "idl-spacey", 0x024C14F6u, 0x400000},
    {"iD", "id", 0x00C907FAu, 0},
    {"iD Melody", "id-melody", 0x00C939EAu, 0},
    {"4U+", "4u", 0x024F6256u, 0x400000},
    {"4U", "4u-plain", 0x024C680Au, 0x400000},
    {"Plus Color", "plus-color", 0x00C2F0ECu, 0},
    {"Hexagontchi", "plus-color-hexa", 0x00C4215Eu, 0},
    {"Meets", "meets", 0x49495053u, 0},
    {"m!x 20th", "mix", 0x02119334u, 0},
    {"m!x Dream V1", "mix", 0x0211C794u, 0},
    {"m!x Dream V2", "mix", 0x0211DC7Cu, 0},
    {"m!x Gift", "mix", 0x02131190u, 0},
    {"m!x Melody", "mix", 0x02112D94u, 0},
    {"m!x Sanrio", "mix", 0x0211D2D8u, 0},
    {"m!x Spacy", "mix", 0x02112D78u, 0},
    {"iD", "idl", 0x024CA942u, 0x400000},  // iD v43: an iD with the iD L's memory map
};
constexpr size_t MIN_FLAT_ROM_SIZE = 0x100000;    // an image with its vector table at offset 0 is at least 1 MB
constexpr size_t MIN_OFFSET_ROM_SIZE = 0x400010;  // ... and with the table at 0x400000 a little more than 4 MB
constexpr size_t LISTED_NAME = 17;                // the Tamagotchi app lists 16 characters of a name
constexpr const char *FLASH_ROM_PATH = "/flash/Built-in.bin";  // not a file: the Tamagotchi app's name for the "rom" partition's game
constexpr esp_partition_subtype_t ROM_SUBTYPE = (esp_partition_subtype_t)0x42;
constexpr uint8_t IMAGE_MAGIC = 0xE9;  // first byte of an app image

// The ones without a vector of their own here: the P's second firmware version is told by its code (its PS_FIRMWARES), the others by smallRom.
static const KnownRom SECOND_PS = {"P's", "ps", 0, 0}, TAMA_GO = {"Tama-Go", "tamago", 0, 0}, FRIENDS = {"Friends", "friends", 0, 0},
                      URATAMA = {"Uratama", "uratama", 0, 0}, CONNECTION_V3 = {"Connection v3", "v3", 0, 0}, CLASSIC = {"Classic", "e0c6", 0, 0};

static const KnownRom *knownRom(size_t size, uint32_t vectorAtStart, uint32_t vectorAt4M) {
  for (const KnownRom &k : KNOWN_ROMS) {
    const bool offset = k.vectorOffset != 0;
    if (k.resetVector == (offset ? vectorAt4M : vectorAtStart) && size >= (offset ? MIN_OFFSET_ROM_SIZE : MIN_FLAT_ROM_SIZE))
      return &k;
  }
  return nullptr;
}

// The ROMs the Tamagotchi app recognises by size and content instead of a reset vector (its tamago.cpp and e0c6.cpp do the same).
static const KnownRom *smallRom(CardBytes &f, size_t size) {
  uint8_t v[4] = {0};
  if (size == 0xA0000) {  // Tama-Go: 640 KB, NMI $D26B and reset $CC00 at 3FFA
    f.read(0x3FFA, v, 4);
    return v[0] == 0x6B && v[1] == 0xD2 && v[2] == 0x00 && v[3] == 0xCC ? &TAMA_GO : nullptr;
  }
  if (size == 0xC0000) {  // Tamagotchi Friends: 768 KB, NMI $D224 and reset $CC00 at FFFA
    f.read(0xFFFA, v, 4);
    return v[0] == 0x24 && v[1] == 0xD2 && v[2] == 0x00 && v[3] == 0xCC ? &FRIENDS : nullptr;
  }
  if (size == 0x80000) {  // Uratama and Connection v3: 512 KB, told apart by the three vectors at 7FFA (as tamago.cpp's romKind)
    uint8_t w[6] = {0};
    f.read(0x7FFA, w, 6);
    if (w[0] == 0xED && w[1] == 0xDF && w[2] == 0x00 && w[3] == 0xC8 && w[4] == 0xB5 && w[5] == 0xDF)
      return &URATAMA;
    return w[0] == 0x47 && w[1] == 0xE2 && w[2] == 0x00 && w[3] == 0xC8 && w[4] == 0x0B && w[5] == 0xE2 ? &CONNECTION_V3 : nullptr;
  }
  if (size != 12288 && size != 16384)  // the first generation: 12-bit words stored big-endian in 16 bits
    return nullptr;
  // Not supported (the owner, 26 November): the Digimon V1-V3 (they go to the Digicube) and Yasashii (eight keys). As in e0c6.cpp.
  if (f.read(0, v, 4) && ((v[0] == 0x05 && v[1] == 0x87 && v[2] == 0x0B && v[3] == 0x71) ||
                          (v[0] == 0x05 && v[1] == 0x5F && v[2] == 0x08 && v[3] == 0x63)))
    return nullptr;
  uint8_t buffer[512];
  for (size_t at = 0; at < size; at += sizeof buffer) {
    if (!f.read(at, buffer, sizeof buffer))
      return nullptr;
    for (size_t i = 0; i < sizeof buffer; i += 2) {
      if (buffer[i] & 0xF0)
        return nullptr;
    }
  }
  return &CLASSIC;
}

// The families of the Epson games, by the Tamagotchi app's title: the version's name in its folder and on a row of its own.
struct Version {
  const char *title;
  uint8_t group;
  const char *name, *full;
};
static const Version VERSIONS[] = {
    {"iD L", BOARD_GROUP_IDL, "iD L", "iD L"},
    {"iD L E", BOARD_GROUP_IDL, "iD L E", "iD L E"},
    {"Spacey", BOARD_GROUP_IDL, "Spacey", "iD L Spacey"},
    {"iD L 15th", BOARD_GROUP_IDL, "15th", "iD L 15th"},
    {"iD", BOARD_GROUP_ID, "iD", "iD"},
    {"iD Melody", BOARD_GROUP_ID, "Melody", "iD Melody"},
    {"4U", BOARD_GROUP_4U, "4U", "4U"},
    {"4U+", BOARD_GROUP_4U, "4U+", "4U+"},
    {"Plus Color", BOARD_GROUP_PLUS_COLOR, "Plus Color", "Plus Color"},
    {"Hexagontchi", BOARD_GROUP_PLUS_COLOR, "Hexagontchi", "Hexagontchi"},
    {"P's", BOARD_GROUP_PS, "P's", "P's"},
    {"m!x 20th", BOARD_GROUP_MIX, "20th", "m!x 20th"},
    {"m!x Dream V1", BOARD_GROUP_MIX, "Dream V1", "m!x Dream V1"},
    {"m!x Dream V2", BOARD_GROUP_MIX, "Dream V2", "m!x Dream V2"},
    {"m!x Gift", BOARD_GROUP_MIX, "Gift", "m!x Gift"},
    {"m!x Melody", BOARD_GROUP_MIX, "Melody", "m!x Melody"},
    {"m!x Sanrio", BOARD_GROUP_MIX, "Sanrio", "m!x Sanrio"},
    {"m!x Spacy", BOARD_GROUP_MIX, "Spacy", "m!x Spacy"},
};

// The Meets, On and Some builds, by the word at BOARD_MEETS_BUILD_OFFSET (the same in the owner's translated copies of a build): the
// dumps the owner has. A build not listed here is a Meets called by its file's name.
struct MeetsBuild {
  uint32_t word;
  uint8_t group;
  const char *name, *full, *build;
};
static const MeetsBuild MEETS_BUILDS[] = {
    {0x001DC8B0u, BOARD_GROUP_MEETS, "Fairy", "Meets Fairy", "v030"},
    {0x001DE300u, BOARD_GROUP_MEETS, "Magic", "Meets Magic", "v031"},
    {0x001DE64Cu, BOARD_GROUP_MEETS, "Magic", "Meets Magic", "v046"},
    {0x001DE85Cu, BOARD_GROUP_MEETS, "Magic", "Meets Magic", "v061"},
    {0x001E5C04u, BOARD_GROUP_MEETS, "Pastel", "Meets Pastel", "v055"},
    {0x001E3EC4u, BOARD_GROUP_MEETS, "Pastel", "Meets Pastel", "v059"},
    {0x001E3E44u, BOARD_GROUP_MEETS, "Sanrio", "Meets Sanrio", "v056"},
    {0x001E50CCu, BOARD_GROUP_MEETS, "Fantasy", "Meets Fantasy", "v047"},
    {0x001E4E44u, BOARD_GROUP_MEETS, "Sweets", "Meets Sweets", "v062"},
    {0x001E41C4u, BOARD_GROUP_ON, "Magic", "ON Magic", "v058"},
    {0x001E277Cu, BOARD_GROUP_ON, "Fairy", "ON Fairy", "v057"},
    {0x001DF164u, BOARD_GROUP_ON, "Wonder Garden", "ON Wonder Garden", "v063"},
    {0x001D7924u, BOARD_GROUP_SOME, "Fairy", "SOME Fairy", "v057"},
    {0x001D9364u, BOARD_GROUP_SOME, "Magic", "SOME Magic", ""},  // (its version is not known)
};

static const MeetsBuild *meetsBuild(uint32_t word) {
  for (const MeetsBuild &b : MEETS_BUILDS) {
    if (b.word == word)
      return &b;
  }
  return nullptr;
}

uint8_t boardGameGroup(const char *title, const char *path, const uint8_t head[4], uint32_t build) {
  if (!strcmp(title, "Meets")) {
    const MeetsBuild *b = meetsBuild(build);
    return b ? b->group : BOARD_GROUP_MEETS;
  }
  for (const Version &v : VERSIONS) {
    if (!strcmp(title, v.title))
      return v.group;
  }
  if (strcmp(title, "Classic"))
    return BOARD_GROUP_NONE;
  return BOARD_GROUP_CLASSIC;
}

size_t boardRomEnding(const char *name) {
  const size_t length = strlen(name);
  if (length > 8 && !strcasecmp(name + length - 8, ".bin.sav"))
    return 8;
  return length > 4 && !strcasecmp(name + length - 4, ".bin") ? 4 : 0;
}

void boardGameFill(BoardGame *g, const char *title, const char *path, uint8_t group, uint32_t build) {
  memset(g, 0, sizeof *g);
  g->folder = boardFolderOf(path);
  const char *base = strrchr(path, '/');  // "/roms/My Tama.bin" -> "My Tama", "/roms/My Tama.bin.sav" -> "My Tama.sav"
  base = base ? base + 1 : path;
  const size_t ending = boardRomEnding(base);
  const char *mark = ending == 8 ? ".sav" : "";  // a tamaemu save beside its ".bin": the two rows must not read the same
  size_t length = strlen(base) - ending;
  if (length + strlen(mark) >= LISTED_NAME)
    length = LISTED_NAME - 1 - strlen(mark);
  memcpy(g->file, base, length);
  strcpy(g->file + length, mark);
  strlcpy(g->tag, title, sizeof g->tag);
  strlcpy(g->path, path, sizeof g->path);
  g->app = BOARD_APP_TAMA;
  g->group = group;
  g->version = BOARD_PIX_AS_LEFT;
  g->order = BOARD_ORDER_LAST;
  const char *name = nullptr, *full = nullptr;
  const MeetsBuild *b = !strcmp(title, "Meets") ? meetsBuild(build) : nullptr;
  if (b) {
    name = b->name;
    full = b->full;
    strlcpy(g->build, b->build, sizeof g->build);
    g->order = (uint8_t)(b - MEETS_BUILDS);
  }
  for (const Version &v : VERSIONS) {
    if (!name && !strcmp(title, v.title)) {
      name = v.name;
      full = v.full;
      g->order = (uint8_t)(&v - VERSIONS);
    }
  }
  if (!name && group == BOARD_GROUP_NONE)  // Tama-Go, Friends: the handheld is the name
    name = full = title;
  if (!name)  // a classic, a Meets build without a name: the file's
    name = full = g->file;
  strlcpy(g->name, name, sizeof g->name);
  strlcpy(g->full, full, sizeof g->full);
}

void boardGamesSort(BoardGame *games, int n) {
  for (int i = 1; i < n; i++) {  // insertion sort: stable, and the list is short
    const BoardGame moved = games[i];
    int j = i;
    while (j > 0 && games[j - 1].order > moved.order) {
      games[j] = games[j - 1];
      j--;
    }
    games[j] = moved;
  }
}

const char *boardGroupName(uint8_t group) {
  static const char *const NAMES[BOARD_GROUP_COUNT] = {"", "iD L", "iD", "4U", "Plus Color", "P's", "Meets", "ON", "SOME", "m!x", "Classic", "Smart", "Pix"};
  return group < BOARD_GROUP_COUNT ? NAMES[group] : "";
}

// ---- the card's own folders ------------------------------------------------------------------------------------------------------

struct BoardFolder {
  char name[BOARD_PATH_BYTES];  // whole: its path is made of it
  char shown[24];               // what a row and a title have room for
  uint8_t parent;  // the folder it is in, 0: /roms itself
};
static BoardFolder *folders = nullptr;  // in PSRAM where there is some: the Smart app has no internal RAM to spare
static int folderCount = 0;

// What boardMakeRomFolders puts in /roms: a folder for each family, in the list's order, and for the games of no family.
static const char *const ROM_FOLDERS[] = {"iD L", "iD", "4U", "Plus Color", "P's", "Meets", "ON", "SOME", "Classic", "Tama-Go", "Friends"};

static bool isFolderView(uint8_t view) {
  return view > BOARD_VIEW_FOLDER && view - BOARD_VIEW_FOLDER <= folderCount;
}

static int folderDepth(int folder) {
  int depth = 0;
  for (; folder; folder = folders[folder - 1].parent)
    depth++;
  return depth;
}

static void folderPath(int folder, char *out, size_t size) {
  if (!folder) {
    strlcpy(out, "/roms", size);
    return;
  }
  folderPath(folders[folder - 1].parent, out, size);
  strlcat(out, "/", size);
  strlcat(out, folders[folder - 1].name, size);
}

// The folder called `name` (its first `length` characters) in folder `parent`, noted if it is new. 0: no room for it.
static uint8_t noteFolder(uint8_t parent, const char *name, size_t length) {
  if (!folders)
    return 0;
  if (length >= sizeof folders[0].name)
    length = sizeof folders[0].name - 1;
  for (int i = 0; i < folderCount; i++) {
    if (folders[i].parent == parent && strlen(folders[i].name) == length && !strncasecmp(folders[i].name, name, length))
      return (uint8_t)(i + 1);
  }
  if (folderCount >= BOARD_FOLDERS_MAX) {
    Serial.printf("[roms] more than %d folders in /roms: %.*s is not looked into\n", BOARD_FOLDERS_MAX, (int)length, name);
    return 0;
  }
  BoardFolder &f = folders[folderCount++];
  memcpy(f.name, name, length);
  f.name[length] = 0;
  strlcpy(f.shown, f.name, sizeof f.shown);
  f.parent = parent;
  return (uint8_t)folderCount;
}

uint8_t boardFolderOf(const char *path) {
  if (strncasecmp(path, "/roms/", 6))
    return 0;
  uint8_t folder = 0;
  for (const char *p = path + 6, *slash; (slash = strchr(p, '/')); p = slash + 1) {
    const uint8_t inner = noteFolder(folder, p, (size_t)(slash - p));
    if (!inner)  // no room: its games count as the folder's it is in
      break;
    folder = inner;
  }
  return folder;
}

int boardFolderCount() {
  return folderCount;
}

uint8_t boardGameView(const BoardGame &g) {
  return g.folder ? (uint8_t)(BOARD_VIEW_FOLDER + g.folder) : g.group;
}

const char *boardViewName(uint8_t view) {
  if (isFolderView(view))
    return folders[view - BOARD_VIEW_FOLDER - 1].shown;
  return boardGroupName(view);
}

uint8_t boardViewParent(uint8_t view) {
  if (!isFolderView(view))
    return BOARD_GROUP_NONE;  // a family's games: back to the top level
  const uint8_t parent = folders[view - BOARD_VIEW_FOLDER - 1].parent;
  return parent ? (uint8_t)(BOARD_VIEW_FOLDER + parent) : BOARD_GROUP_NONE;
}

bool boardViewHolds(uint8_t view, uint8_t gameView) {
  if (gameView == view)
    return true;
  if (!isFolderView(view))
    return false;
  for (uint8_t v = boardViewParent(gameView); v; v = boardViewParent(v)) {
    if (v == view)
      return true;
  }
  return false;
}

static uint8_t appRomsSeen = 0;    // boardAppRom's bits of the files the last boardScanCard passed
static uint8_t appRomsPlaced = 0;  // the bits of those found by what is in them, under other names (boardAppRomSeen)
constexpr int APP_ROMS = 3;
static char (*appRomPlaces)[BOARD_PATH_BYTES] = nullptr;  // where the others are (in PSRAM, with the folder table)
static bool appRomsKnown = false;  // ... and it read that folder to its end
static bool scanAnswered = true;   // the card gave every folder so far

// The game pictures the last boardScanCard walked past, as hashes of their paths: a list tells a game without a picture without
// opening a file for it (an SD open for every row moved over made the game list lag, 19 November).
constexpr int KNOWN_PREVIEWS_MAX = 64;
static uint32_t *knownPreviews = nullptr;  // (with strayPreviews: taken with the folder table in boardScanCard, in PSRAM where there is any. As statics
                                           // the two cost 1 KB of internal RAM in every app, and the Smart app, which has none to spare, no longer linked)
static int knownPreviewCount = 0;
static bool knownPreviewsComplete = false;  // false: no scan yet, one stopped early, or too many pictures: a picture not noted may exist

static uint32_t pathHash(const char *path) {
  uint32_t h = 2166136261u;
  while (*path)
    h = (h ^ (uint8_t)*path++) * 16777619u;
  return h;
}

// Pictures still beside their games (where they were kept until 22 November), moved into BOARD_PREVIEW_FOLDER after the scan.
constexpr int STRAY_PREVIEWS_MAX = 8;  // more than this: the rest move at the next scan
constexpr size_t STRAY_PATH_BYTES = BOARD_PATH_BYTES;
static char (*strayPreviews)[STRAY_PATH_BYTES] = nullptr;
static int strayPreviewCount = 0;
static void moveStrayPreviews();

static void notePreview(const char *path) {
  const size_t length = strlen(path);
  if (length <= 4 || strcasecmp(path + length - 4, ".prv") || !knownPreviews || !strayPreviews)
    return;
  if (strncasecmp(path, BOARD_PREVIEW_FOLDER "/", strlen(BOARD_PREVIEW_FOLDER) + 1)) {
    if (strayPreviewCount < STRAY_PREVIEWS_MAX && length < STRAY_PATH_BYTES)
      strlcpy(strayPreviews[strayPreviewCount++], path, STRAY_PATH_BYTES);
    return;
  }
  if (knownPreviewCount < KNOWN_PREVIEWS_MAX)
    knownPreviews[knownPreviewCount++] = pathHash(path);
  else
    knownPreviewsComplete = false;
}

static bool endsWith(const char *name, const char *ending) {
  const size_t n = strlen(name), e = strlen(ending);
  return n > e && !strcasecmp(name + n - e, ending);
}

// One folder's files, noting the folders in it when `noteInner`. False: `onFile` asked to stop. Read from the file system itself, which
// gives each file's size and date with its name: the SD library opens every file it lists, about 24 ms each, and the game list took seconds
// to open (111 files on the owner's card, 20 November).
static bool scanFolder(const char *dir, uint8_t folder, bool noteInner, bool (*onFile)(const BoardFile &f, void *context), void *context,
                       const char *onlyEnding) {
  char path[BOARD_BESIDE_BYTES + 2];
  snprintf(path, sizeof path, "%s%s", CARD_DRIVE, dir);
  FF_DIR d;
  FILINFO e;
  FRESULT answer = f_opendir(&d, path);
  if (answer != FR_OK) {
    scanAnswered = scanAnswered && (answer == FR_NO_PATH || answer == FR_NO_FILE);  // (not there: nothing is missing)
    return true;
  }
  bool going = true;
  while (going && (answer = f_readdir(&d, &e)) == FR_OK && e.fname[0]) {
    const char *name = e.fname;
    if (name[0] == '.')  // hidden files, and a Mac's "._" shadows of the real ones
      continue;
    if (e.fattrib & AM_DIR) {
      if (noteInner && strcasecmp(name, "System Volume Information"))
        noteFolder(folder, name, strlen(name));
      continue;
    }
    snprintf(path, sizeof path, "%s/%s", strcmp(dir, "/") ? dir : "", name);
    notePreview(path);
    const uint8_t named = boardAppRom(path);
    appRomsSeen |= named;
    if (onlyEnding && !endsWith(name, onlyEnding) && !(boardRomEnding(name) == 8 && !strcasecmp(onlyEnding, ".bin")))
      continue;  // (a list of games takes the tamaemu saves too: board_games.h)
    going = onFile({path, strrchr(path, '/') + 1, (uint32_t)e.fsize, (uint32_t)e.fdate << 16 | e.ftime}, context);
  }
  scanAnswered = scanAnswered && answer == FR_OK;
  f_closedir(&d);
  return going;
}

bool boardScanCard(bool (*onFile)(const BoardFile &f, void *context), void *context, const char *onlyEnding) {
  if (!folders)
    folders = (BoardFolder *)heap_caps_malloc(BOARD_FOLDERS_MAX * sizeof *folders, MALLOC_CAP_SPIRAM);
  if (!folders)  // a board without PSRAM
    folders = (BoardFolder *)malloc(BOARD_FOLDERS_MAX * sizeof *folders);
  if (!knownPreviews) {
    knownPreviews = (uint32_t *)heap_caps_malloc(KNOWN_PREVIEWS_MAX * sizeof *knownPreviews, MALLOC_CAP_SPIRAM);
    if (!knownPreviews)
      knownPreviews = (uint32_t *)malloc(KNOWN_PREVIEWS_MAX * sizeof *knownPreviews);
  }
  if (!strayPreviews) {
    strayPreviews = (char (*)[STRAY_PATH_BYTES])heap_caps_malloc(STRAY_PREVIEWS_MAX * STRAY_PATH_BYTES, MALLOC_CAP_SPIRAM);
    if (!strayPreviews)
      strayPreviews = (char (*)[STRAY_PATH_BYTES])malloc(STRAY_PREVIEWS_MAX * STRAY_PATH_BYTES);
  }
  if (!appRomPlaces) {
    appRomPlaces = (char (*)[BOARD_PATH_BYTES])heap_caps_malloc(APP_ROMS * BOARD_PATH_BYTES, MALLOC_CAP_SPIRAM);
    if (!appRomPlaces)
      appRomPlaces = (char (*)[BOARD_PATH_BYTES])malloc(APP_ROMS * BOARD_PATH_BYTES);
  }
  folderCount = 0;
  knownPreviewCount = 0;
  knownPreviewsComplete = false;
  strayPreviewCount = 0;
  appRomsSeen = 0;
  appRomsKnown = false;
  scanAnswered = true;
  if (!scanFolder("/", 0, false, onFile, context, onlyEnding))
    return scanAnswered;
  appRomsKnown = scanAnswered;
  if (!scanFolder("/roms", 0, true, onFile, context, onlyEnding))
    return scanAnswered;
  char path[BOARD_BESIDE_BYTES];
  for (int i = 1; i <= folderCount; i++) {  // folderCount grows as the folders inside are noted: one level after another
    folderPath(i, path, sizeof path);
    if (!scanFolder(path, (uint8_t)i, folderDepth(i) < BOARD_FOLDER_DEPTH, onFile, context, onlyEnding))
      return scanAnswered;
  }
  moveStrayPreviews();
  if (!scanFolder(BOARD_PREVIEW_FOLDER, 0, false, onFile, context, onlyEnding))
    return scanAnswered;
  knownPreviewsComplete = scanAnswered && knownPreviews && knownPreviewCount < KNOWN_PREVIEWS_MAX;
  return scanAnswered;
}

bool boardPreviewMaybe(const BoardGame &g) {
  if (!knownPreviewsComplete)
    return true;
  char path[BOARD_BESIDE_BYTES];
  boardPreviewPath(g, path, sizeof path);
  const uint32_t h = pathHash(path);
  for (int i = 0; i < knownPreviewCount; i++) {
    if (knownPreviews[i] == h)
      return true;
  }
  return false;
}

void boardMakeRomFolders() {
  File roms = SD.open("/roms");
  if (roms && roms.isDirectory()) {  // the owner's folders are the owner's: only a /roms with none gets the starting set
    for (File f = roms.openNextFile(); f; f = roms.openNextFile()) {
      const bool folder = f.isDirectory() && f.name()[0] != '.';
      f.close();
      if (folder) {
        roms.close();
        return;
      }
    }
  }
  if (roms)
    roms.close();
  else if (!SD.mkdir("/roms"))
    return;
  char path[32];
  for (const char *name : ROM_FOLDERS) {
    snprintf(path, sizeof path, "/roms/%s", name);
    SD.mkdir(path);
  }
  Serial.println("[roms] made /roms and a folder for each family");
}

// ---- game pictures -------------------------------------------------------------------------------------------------------------------

static const uint8_t PREVIEW_MAGIC[4] = {'T', 'P', 'V', '1'};

void boardPreviewPathOf(const char *romPath, char *out, size_t size) {
  if (!strcmp(romPath, FLASH_ROM_PATH))
    romPath = "/Built-in.bin";
  const char *name = romPath[0] == '/' ? romPath + 1 : romPath;
  if (!strncasecmp(name, "roms/", 5))
    name += 5;
  snprintf(out, size, "%s/%s", BOARD_PREVIEW_FOLDER, name);
  for (char *c = out + strlen(BOARD_PREVIEW_FOLDER) + 1; *c; c++) {
    if (*c == '/')
      *c = '_';  // one folder for every picture: the game's folders become part of its name
  }
  const size_t length = strlen(out);
  if (length > 4 && !strcasecmp(out + length - 4, ".bin"))
    out[length - 4] = 0;
  strlcat(out, ".prv", size);
}

void boardPreviewPath(const BoardGame &g, char *out, size_t size) {
  boardPreviewPathOf(g.path[0] ? g.path : g.app == BOARD_APP_SMART ? "/smart.bin" : "/pix.bin", out, size);
}

// The pictures notePreview found beside their games go into the pictures' folder (one already there for the same game wins).
static void moveStrayPreviews() {
  if (!strayPreviewCount)
    return;
  if (!SD.exists(BOARD_PREVIEW_FOLDER))
    SD.mkdir(BOARD_PREVIEW_FOLDER);
  char romPath[BOARD_PATH_BYTES], to[BOARD_BESIDE_BYTES];
  for (int i = 0; i < strayPreviewCount; i++) {
    const char *from = strayPreviews[i];
    strlcpy(romPath, from, sizeof romPath);
    strcpy(romPath + strlen(romPath) - 4, ".bin");  // "<game>.prv" belonged to "<game>.bin"
    boardPreviewPathOf(romPath, to, sizeof to);
    const bool moved = SD.exists(to) ? SD.remove(from) : SD.rename(from, to);
    Serial.printf("[roms] game picture %s -> %s%s\n", from, to, moved ? "" : ": COULD NOT MOVE");
  }
  strayPreviewCount = 0;
}

bool boardPreviewSave(const char *romPath, const uint16_t *image, int w, int h) {
  if (w <= 0 || h <= 0)
    return false;
  char path[BOARD_BESIDE_BYTES];
  boardPreviewPathOf(romPath, path, sizeof path);
  if (!SD.exists(BOARD_PREVIEW_FOLDER))
    SD.mkdir(BOARD_PREVIEW_FOLDER);
  uint16_t row[BOARD_PREVIEW_SIZE];
  File f = SD.open(path, FILE_WRITE);
  if (!f)
    return false;
  const uint16_t size[2] = {BOARD_PREVIEW_SIZE, BOARD_PREVIEW_SIZE};
  bool ok = f.write(PREVIEW_MAGIC, 4) == 4 && f.write((const uint8_t *)size, 4) == 4;
  for (int y = 0; y < BOARD_PREVIEW_SIZE && ok; y++) {  // nearest pixel: the handheld's pixels stay sharp
    const uint16_t *source = image + (size_t)(y * h / BOARD_PREVIEW_SIZE) * w;
    for (int x = 0; x < BOARD_PREVIEW_SIZE; x++)
      row[x] = source[x * w / BOARD_PREVIEW_SIZE];
    ok = f.write((const uint8_t *)row, sizeof row) == sizeof row;
  }
  f.close();
  return ok;
}

bool boardPreviewLoad(const BoardGame &g, uint16_t *image, bool (*stop)()) {
  char path[BOARD_BESIDE_BYTES];
  boardPreviewPath(g, path, sizeof path);
  CardBytes f(path);
  uint8_t head[8];
  if (!f.read(0, head, sizeof head) || memcmp(head, PREVIEW_MAGIC, 4) || head[4] != BOARD_PREVIEW_SIZE || head[6] != BOARD_PREVIEW_SIZE)
    return false;
  constexpr uint32_t BYTES = (uint32_t)BOARD_PREVIEW_SIZE * BOARD_PREVIEW_SIZE * 2, STEP = 4096;  // (each to an even place in the file: read in one go)
  for (uint32_t at = 0, n; at < BYTES; at += n) {
    n = min<uint32_t>(BYTES - at, at ? STEP : STEP - sizeof head);
    if ((stop && stop()) || !f.read(sizeof head + at, (uint8_t *)image + at, n))
      return false;
  }
  return true;
}

// ---- what the list shows -----------------------------------------------------------------------------------------------------------

int boardGroupSize(const uint8_t *groupOf, int n, uint8_t group) {
  int size = 0;
  for (int i = 0; i < n; i++)
    size += boardViewHolds(group, groupOf[i]);
  return size;
}

// A family's or folder's place in a view: its own row with two or more games, its one game's row, nothing when it is empty.
static void addViewRow(const uint8_t *groupOf, int n, uint8_t view, int16_t *rows, int *count, int max) {
  const int size = boardGroupSize(groupOf, n, view);
  if (size >= 2 && *count < max) {
    rows[(*count)++] = (int16_t)-view;
  } else if (size == 1) {
    for (int i = 0; i < n && *count < max; i++) {
      if (boardViewHolds(view, groupOf[i]))
        rows[(*count)++] = (int16_t)i;
    }
  }
}

static bool namedAsFamily(const char *name) {
  for (uint8_t g = BOARD_GROUP_NONE + 1; g < BOARD_GROUP_COUNT; g++) {
    if (!strcasecmp(name, boardGroupName(g)))
      return true;
  }
  return false;
}

int boardGamesView(const uint8_t *groupOf, int n, uint8_t open, int16_t *rows, int max) {
  int count = 0;
  if (isFolderView(open)) {  // a card folder: the folders in it, then its games
    for (int f = 1; f <= folderCount; f++) {
      if (folders[f - 1].parent == open - BOARD_VIEW_FOLDER)
        addViewRow(groupOf, n, (uint8_t)(BOARD_VIEW_FOLDER + f), rows, &count, max);
    }
  }
  if (open != BOARD_GROUP_NONE) {
    for (int i = 0; i < n && count < max; i++) {
      if (groupOf[i] == open)
        rows[count++] = (int16_t)i;
    }
    return count;
  }
  for (uint8_t g = BOARD_GROUP_NONE + 1; g < BOARD_GROUP_COUNT; g++) {
    if (g == BOARD_GROUP_SMART) {  // after the ROMs' families: the card's other folders, then the games of no family; then the apps
      for (int f = 1; f <= folderCount; f++) {
        if (!folders[f - 1].parent && !namedAsFamily(folders[f - 1].name))
          addViewRow(groupOf, n, (uint8_t)(BOARD_VIEW_FOLDER + f), rows, &count, max);
      }
      for (int i = 0; i < n && count < max; i++) {
        if (groupOf[i] == BOARD_GROUP_NONE)
          rows[count++] = (int16_t)i;
      }
    }
    addViewRow(groupOf, n, g, rows, &count, max);
    for (int f = 1; f <= folderCount; f++) {  // a folder named as the family stands beside it
      if (!folders[f - 1].parent && !strcasecmp(folders[f - 1].name, boardGroupName(g)))
        addViewRow(groupOf, n, (uint8_t)(BOARD_VIEW_FOLDER + f), rows, &count, max);
    }
  }
  return count;
}

void boardGamesRowText(const BoardGame *games, int n, int16_t row, uint8_t open, char *name, size_t nameSize, char *tag, size_t tagSize) {
  if (row < 0) {
    const uint8_t view = (uint8_t)-row;
    int size = 0;
    for (int i = 0; i < n; i++)
      size += boardViewHolds(view, boardGameView(games[i]));
    strlcpy(name, boardViewName(view), nameSize);
    snprintf(tag, tagSize, isFolderView(view) ? "%d games >" : "%d versions >", size);
    return;
  }
  const BoardGame &g = games[row];
  const bool inFamily = open != BOARD_GROUP_NONE && open < BOARD_GROUP_COUNT;  // its family's name is the title: the short name
  const char *shown = inFamily ? g.name : g.full;
  strlcpy(name, shown, nameSize);
  tag[0] = 0;
  // A tamaemu save (board_games.h) has its game's name, in its game's list, and "Emu" at the end of the row (the owner, 4 December:
  // the save and the ".bin" beside it could not be told apart). It is no twin of the ".bin": that row stays as it was.
  const bool emu = boardRomEnding(g.path) == 8;
  bool twin = false, sameBuild = false;  // another row reads the same: each says its firmware version, or (the same build) its file
  for (int i = 0; i < n; i++) {
    if (i != row && boardGameView(games[i]) == boardGameView(g) && !strcmp(inFamily ? games[i].name : games[i].full, shown) &&
        (boardRomEnding(games[i].path) == 8) == emu) {
      twin = true;
      if (!g.build[0] || !strcmp(games[i].build, g.build))
        sameBuild = true;
    }
  }
  if (twin)
    strlcpy(tag, sameBuild ? g.file : g.build, tagSize);
  else if (emu)
    strlcpy(tag, "Emu", tagSize);
  if (!tag[0] && g.file[0] && !strcmp(g.name, g.file))  // called by its file: say what it is
    strlcpy(tag, g.tag, tagSize);
}

static void add(BoardGame *out, int *count, const char *path, const char *title, const uint8_t head[4], uint32_t build) {
  boardGameFill(&out[(*count)++], title, path, boardGameGroup(title, path, head, build), build);
}

struct ScanTarget {
  BoardGame *out;
  int *count;
  int max;
  void (*progress)(int filesSeen, int gamesFound);
  int seen;
};

static bool isSecondPs(CardBytes &bytes, size_t size) {
  static const struct {
    uint32_t at;
    uint16_t word;
  } CODE[] = {{0x528972, 0x6C59}, {0x528984, 0x6C69}, {0x528994, 0x6C19}, {0x5289A6, 0x6C39}, {0x5289D0, 0x2E19}, {0x5289E2, 0x6C19}, {0x528A06, 0x2E19}, {0x528A18, 0x6C69}};
  if (size != 0x800000)
    return false;
  for (const auto &c : CODE) {
    uint16_t word = 0;
    if (!bytes.read(c.at, &word, 2) || word != c.word)
      return false;
  }
  return true;
}

// Which game a file of the card is, or null: no ROM the Tamagotchi app knows. `head`: its first four bytes; `build`: a Meets' word.
static const KnownRom *romOfFile(const BoardFile &f, uint32_t *head, uint32_t *build) {
  *head = *build = 0;
  const size_t ending = boardRomEnding(f.name);
  if (!ending || strlen(f.path) >= sizeof(BoardGame::path) || boardAppRom(f.path))
    return nullptr;
  CardBytes bytes(f.path);
  uint32_t vectorAt4M = 0;
  bytes.read(0, head, 4);
  const KnownRom *rom = knownRom(f.size, *head, 0);
  if (!rom && f.size >= MIN_OFFSET_ROM_SIZE && bytes.read(0x400000, &vectorAt4M, 4))  // (slow: the file system follows the file that far)
    rom = knownRom(f.size, *head, vectorAt4M);
  if (!rom && ending == 4)  // (a ".bin.sav" is a game only where the save is part of the flash: board_games.h)
    rom = smallRom(bytes, f.size);
  if (!rom && isSecondPs(bytes, f.size))
    rom = &SECOND_PS;
  if (!rom && ending == 4) {
    if (const uint8_t bit = boardAppRomLook(f.path, f.size))
      boardAppRomSeen(bit, f.path);  // (none of the Tamagotchi app's: boardGamesAddApps lists it)
  }
  if (rom && !strcmp(rom->title, "Meets"))
    bytes.read(BOARD_MEETS_BUILD_OFFSET, build, 4);
  return rom;
}

static bool listRomFile(const BoardFile &f, void *context) {
  ScanTarget &t = *(ScanTarget *)context;
  t.seen++;
  uint32_t head, build;
  if (const KnownRom *rom = romOfFile(f, &head, &build))  // files that are not a ROM the Tamagotchi app knows are not listed
    add(t.out, t.count, f.path, rom->title, (const uint8_t *)&head, build);
  if (t.progress)
    t.progress(t.seen, *t.count);
  return *t.count < t.max;
}

// An app's slot, only if an app image is really in it. The Pix slot (app2) has been part of other areas (the end of app0, then the
// end of "smartrom") and may still hold what they left: there the image's description block must be readable too (as the Tamagotchi app checks it).
static const esp_partition_t *appPartition(BoardApp app) {
  const esp_partition_subtype_t subtype = app == BOARD_APP_SMART ? ESP_PARTITION_SUBTYPE_APP_OTA_1
                                          : app == BOARD_APP_PIX ? ESP_PARTITION_SUBTYPE_APP_OTA_2
                                                                 : ESP_PARTITION_SUBTYPE_APP_OTA_0;
  const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, subtype, NULL);
  uint8_t first = 0;
  if (!p || esp_partition_read(p, 0, &first, 1) != ESP_OK || first != IMAGE_MAGIC)
    return NULL;
  esp_app_desc_t description;
  if (app == BOARD_APP_PIX && esp_ota_get_partition_description(p, &description) != ESP_OK)
    return NULL;
  return p;
}

// The game in the chip's own flash, or null.
static const KnownRom *romInChip(uint32_t *head) {
  const esp_partition_t *rom = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ROM_SUBTYPE, "rom");
  uint32_t vectorAt4M = 0;
  if (!rom || esp_partition_read(rom, 0, head, 4) != ESP_OK)
    return nullptr;
  if (rom->size >= 0x400004)
    esp_partition_read(rom, 0x400000, &vectorAt4M, 4);
  return knownRom(rom->size, *head, vectorAt4M);
}

int boardRomsFound(BoardRom *out, int max) {
  struct Found {
    BoardRom *out;
    int count, max;
    void add(const char *path, const KnownRom &rom, const uint32_t &head, uint32_t build) {
      BoardRom &r = out[count++];
      strlcpy(r.path, path, sizeof r.path);
      r.title = rom.title;
      r.device = rom.device;
      const uint8_t group = boardGameGroup(rom.title, path, (const uint8_t *)&head, build);
      // Its folder of /roms (ROM_FOLDERS): its family's, or the handheld's own.
      r.folder = group != BOARD_GROUP_NONE ? boardGroupName(group) : &rom == &TAMA_GO || &rom == &FRIENDS ? rom.title : nullptr;
    }
  } found = {out, 0, min(max, BOARD_ROMS_MAX)};
  uint32_t head = 0;
  const KnownRom *inChip = romInChip(&head);
  if (inChip && found.max)
    found.add(FLASH_ROM_PATH, *inChip, head, 0);
  boardAppRomsForget();
  boardScanCard([](const BoardFile &f, void *context) {
    Found &t = *(Found *)context;
    uint32_t start, build;
    const KnownRom *rom = t.count < t.max ? romOfFile(f, &start, &build) : nullptr;
    if (rom)
      t.add(f.path, *rom, start, build);
    return t.count < t.max;
  }, &found, ".bin");
  return found.count;
}

int boardGamesList(BoardGame *out, int max, void (*progress)(int filesSeen, int gamesFound)) {
  int count = 0;
  const int romsMax = min(max, BOARD_ROMS_MAX);
  uint32_t head = 0;
  const KnownRom *inChip = romInChip(&head);
  if (inChip && count < romsMax)
    add(out, &count, FLASH_ROM_PATH, inChip->title, (const uint8_t *)&head, 0);
  ScanTarget target = {out, &count, romsMax, progress, 0};
  boardAppRomsForget();
  if (count < romsMax)
    boardScanCard(listRomFile, &target, ".bin");
  boardGamesAddApps(out, &count, max, boardPixFiles());
  boardGamesSort(out, count);
  return count;
}

// The Pix app's games, as its game.cpp has them: the "pxgame" choice is the index here.
struct PixVersion {
  const char *name, *path;
};
static const PixVersion PIX_VERSIONS[] = {{"Pix Party", "/pix_party.bin"}, {"Pix", "/pix_v3.bin"}};
constexpr const char *PIX_GAME_KEY = "pxgame";
constexpr const char *SMART_ROM_PATH = "/smart.bin";  // the Smart app's ROM (its romcache.cpp)

static bool onCard(const char *path) {  // (SD.exists opens the file)
  char full[BOARD_PATH_BYTES + 4];
  snprintf(full, sizeof full, "%s%s", CARD_DRIVE, path);
  return f_stat(full, nullptr) == FR_OK;
}

uint8_t boardAppRom(const char *path) {
  if (!strcasecmp(path, SMART_ROM_PATH))
    return BOARD_SMART_ROM;
  for (int i = 0; i < 2; i++) {
    if (!strcasecmp(path, PIX_VERSIONS[i].path))
      return (uint8_t)(1 << i);
  }
  return 0;
}

// What tells them (the web page's files.js knows the same): the Smart's flash header, which the dump of a patch card has 0x400 bytes in; the Pix's
// chip name and the checksum of the start of its program, the core's own rom_id (pix_machine.h).
uint8_t boardAppRomLook(const char *path, uint32_t size) {
  constexpr uint32_t PIX_BYTES = 0x800000, SMART_BYTES = 0x1000000, PIECE = 4096;
  static const char SMART_START[] = "GP-SPIF-HEADER--", PIX_START[] = "SNC7320A";
  if (size != PIX_BYTES && size != SMART_BYTES)
    return 0;
  CardBytes file(path);
  char start[16];
  if (size == SMART_BYTES) {
    for (uint32_t at : {0u, 0x400u}) {
      if (file.read(at, start, 16) && !memcmp(start, SMART_START, 16))
        return BOARD_SMART_ROM;
    }
    return 0;
  }
  if (!file.read(0, start, 8) || memcmp(start, PIX_START, 8))
    return 0;
  uint8_t *piece = (uint8_t *)heap_caps_malloc(PIECE, MALLOC_CAP_SPIRAM);
  uint32_t crc = 0;
  bool whole = piece != nullptr;
  for (uint32_t at = 0x1000; whole && at < 0x21000; at += PIECE) {
    whole = file.read(at, piece, PIECE);
    crc = esp_rom_crc32_le(crc, piece, PIECE);
  }
  free(piece);
  return !whole ? 0 : crc == 0x58dbbbd0u ? BOARD_PIX_PARTY : crc == 0x81450a54u ? BOARD_PIX_V3 : 0;
}

static int appRomIndex(uint8_t bit) {
  return bit == BOARD_SMART_ROM ? 2 : bit == BOARD_PIX_V3 ? 1 : 0;
}

static const char *appRomName(uint8_t bit) {
  return bit == BOARD_SMART_ROM ? SMART_ROM_PATH : PIX_VERSIONS[appRomIndex(bit)].path;
}

void boardAppRomSeen(uint8_t bit, const char *path) {
  if (!bit || !appRomPlaces || strlen(path) >= BOARD_PATH_BYTES || (appRomsPlaced & bit) || boardAppRom(path))
    return;
  strcpy(appRomPlaces[appRomIndex(bit)], path);
  appRomsPlaced |= bit;
}

void boardAppRomsForget() {
  appRomsPlaced = 0;
}

const char *boardAppRomPath(uint8_t bit) {
  return (appRomsPlaced & bit) && !(appRomsSeen & bit) ? appRomPlaces[appRomIndex(bit)] : appRomName(bit);
}

bool boardAppRomLine(int index, char *out, size_t size) {
  static const char *const KINDS[APP_ROMS] = {"pix-party", "pix", "smart"};
  for (const uint8_t bit : {BOARD_PIX_PARTY, BOARD_PIX_V3, BOARD_SMART_ROM}) {
    if (appRomIndex(bit) == index && (appRomsPlaced & bit) && !(appRomsSeen & bit)) {
      snprintf(out, size, "[app] %s = %s\n", appRomPlaces[index], KINDS[index]);
      return true;
    }
  }
  return false;
}

static const char *const APP_ROM_KEYS[APP_ROMS] = {"pxpath0", "pxpath1", "smpath"};  // where a ROM that is not under its known name was started last

bool boardAppRomFind(uint8_t bit, char *out, size_t size) {
  strlcpy(out, appRomName(bit), size);
  if (onCard(out))
    return true;
  const char *key = APP_ROM_KEYS[appRomIndex(bit)];
  Preferences p;  // (its own handle: the Pix opens the shared one later)
  const bool noted = p.begin("tama", true) && p.isKey(key);
  if (noted)
    p.getString(key, out, size);
  p.end();
  if (noted && onCard(out))
    return true;
  boardAppRomsForget();
  boardScanCard([](const BoardFile &f, void *wanted) {
    if (boardAppRomLook(f.path, f.size) == *(uint8_t *)wanted)
      boardAppRomSeen(*(uint8_t *)wanted, f.path);
    return !(appRomsPlaced & *(uint8_t *)wanted);
  }, &bit, ".bin");
  if (!(appRomsPlaced & bit)) {
    strlcpy(out, appRomName(bit), size);
    return false;
  }
  strlcpy(out, appRomPlaces[appRomIndex(bit)], size);
  Serial.printf("[roms] %s is at %s\n", appRomName(bit), out);
  if (p.begin("tama", false))
    p.putString(key, out);
  p.end();
  return true;
}

void boardAppRomChoose(const BoardGame &g, Preferences &prefs) {
  if (g.app == BOARD_APP_TAMA || !g.path[0])
    return;
  const uint8_t bit = g.app == BOARD_APP_SMART ? BOARD_SMART_ROM : g.version == 1 ? BOARD_PIX_V3 : BOARD_PIX_PARTY;
  if (strcasecmp(g.path, appRomName(bit)))
    prefs.putString(APP_ROM_KEYS[appRomIndex(bit)], g.path);
}

uint8_t boardPixFiles() {
  if (appRomsKnown)
    return appRomsSeen | appRomsPlaced;
  uint8_t files = appRomsPlaced;
  for (int i = 0; i < 2; i++) {
    if (onCard(PIX_VERSIONS[i].path))
      files |= (uint8_t)(1 << i);
  }
  if (onCard(SMART_ROM_PATH))
    files |= BOARD_SMART_ROM;
  return files;
}

static void addApp(BoardGame *out, int *count, BoardApp app, const char *name, uint8_t version, const char *path) {
  BoardGame &g = out[(*count)++];
  memset(&g, 0, sizeof g);
  strlcpy(g.name, name, sizeof g.name);
  strlcpy(g.full, name, sizeof g.full);
  strlcpy(g.tag, app == BOARD_APP_SMART ? "Smart" : "Pix", sizeof g.tag);
  strlcpy(g.path, path, sizeof g.path);
  g.app = app;
  g.group = app == BOARD_APP_SMART ? BOARD_GROUP_SMART : BOARD_GROUP_PIX;
  g.version = version;
  g.order = version;  // Pix Party before Pix
  g.folder = boardFolderOf(path);
}

void boardGamesAddApps(BoardGame *out, int *count, int max, uint8_t pixFiles) {
  // An app is listed for its ROM on the card, as every other game is: installed but without the file it has no row. (The Pix had a
  // plain "Pix" row then and the Smart its row whatever the card held: both only led to the app's "no ROM" screen. The owner, 30 November.)
  if ((pixFiles & BOARD_SMART_ROM) && *count < max && appPartition(BOARD_APP_SMART))
    addApp(out, count, BOARD_APP_SMART, "Smart", BOARD_PIX_AS_LEFT, boardAppRomPath(BOARD_SMART_ROM));
  if (!(pixFiles & (BOARD_PIX_PARTY | BOARD_PIX_V3)) || !appPartition(BOARD_APP_PIX))
    return;
  for (int i = 0; i < 2; i++) {
    if ((pixFiles & (1 << i)) && *count < max)
      addApp(out, count, BOARD_APP_PIX, PIX_VERSIONS[i].name, (uint8_t)i, boardAppRomPath((uint8_t)(1 << i)));
  }
}

bool boardGamesInstalled(const BoardGame &game) {
  return appPartition(game.app) != NULL;
}

bool boardUsbHandOver(Preferences &prefs, uint8_t from) {
  const esp_partition_t *p = appPartition(BOARD_APP_TAMA);
  if (!p || esp_ota_set_boot_partition(p) != ESP_OK)
    return false;
  prefs.putUChar(BOARD_USB_FROM_KEY, from);
  return true;
}

bool boardUsbHandBack(uint8_t from) {
  const esp_partition_t *p = NULL;
  if (from == BOARD_USB_FROM_SMART || from == BOARD_USB_FROM_PIX) {
    p = appPartition(from == BOARD_USB_FROM_SMART ? BOARD_APP_SMART : BOARD_APP_PIX);
  } else if (from == BOARD_USB_FROM_MEETS) {  // the Meets / On app (app3): an image must really be there, as for the Pix slot
    p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_3, NULL);
    uint8_t first = 0;
    esp_app_desc_t description;
    if (p && (esp_partition_read(p, 0, &first, 1) != ESP_OK || first != IMAGE_MAGIC ||
              esp_ota_get_partition_description(p, &description) != ESP_OK))
      p = NULL;
  }
  return p && esp_ota_set_boot_partition(p) == ESP_OK;
}

bool boardGamesStart(const BoardGame &game, Preferences &prefs) {
  const esp_partition_t *p = appPartition(game.app);
  if (!p || esp_ota_set_boot_partition(p) != ESP_OK)
    return false;
  prefs.putBool("pickgame", false);  // straight into the game: the list has been shown here
  prefs.putBool("fromsmart", false);
  prefs.putBool("frompix", false);
  boardAppRomChoose(game, prefs);
  if (game.app == BOARD_APP_PIX && game.version != BOARD_PIX_AS_LEFT)
    prefs.putUChar(PIX_GAME_KEY, game.version);  // which of its games the Pix app starts (its game.cpp reads this)
  // A ROM other than the one the Tamagotchi app played last starts with a reset-button press, as when that app switches games
  // itself (its lifecycleBootPick); the one it played last goes on from where it was left.
  if (game.app == BOARD_APP_TAMA && prefs.getString("sdpath", "") != game.path) {
    prefs.putString("sdpath", game.path);
    prefs.putBool("rst", true);
  }
  return true;
}
