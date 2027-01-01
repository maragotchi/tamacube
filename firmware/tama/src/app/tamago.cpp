#include "tamago.h"
#include <board_replay.h>
#include "mono_lcd.h"
#include "tamago_icons.h"
#include "v3_icons.h"

#include <SD.h>
#include <board_games.h>
#include <board_loading.h>
#include <dirent.h>
#include <TamaBoard.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <math.h>

#include "../tamago/tamago_core.h"
#include "../tamago/tamago_petting.h"
#include "../tamago/v3_core.h"
#include "../uratama/ura_core.h"
#include "../uratama/ura_face.h"
#include "app.h"
#include "audio.h"
#include "battery_meter.h"
#include "buttons.h"
#include "cardsave.h"
#include "core_exports.h"
#include "display.h"
#include "figure_pieces.h"
#include "power.h"
#include "game.h"
#include "layout.h"
#include "link.h"
#include "menus.h"
#include "petting.h"
#include "romcard.h"
#include "toy_link.h"
#include "ui.h"

constexpr uint32_t KEY_HOLD_MS = 120;         // a tap is held at least this long: the toy wakes on the key and then reads it
constexpr uint64_t RUN_MAX_US = 100000;       // never run more than this much toy time in one pass (after a menu the clock restarts)
constexpr uint64_t CATCH_UP_MAX_US = 2000000;  // time the toy fell behind (the screen coming on, a picture saved) is run in the next passes, up to this
constexpr uint32_t SAVE_EVERY_MS = 60000;
constexpr uint64_t LATE_OK_US = 30000;  // a pass this much slower than the toy time it ran still counts as kept up (the loops below)
constexpr int FIGURE_CD_PINS = 1;             // the two "cart detect" pins of a normal figure (see docs/notes/tamago.md)
constexpr uint32_t ROM_BYTES_TAMAGO = TG_ROM_SIZE;   // 640 KB
constexpr uint32_t ROM_BYTES_FRIENDS = 0xC0000;      // 768 KB
constexpr int PICTURE_TOP = (LCD_PX - TAMAGO_H * 8) / 2;  // the 48 x 31 picture is drawn 8x, centred in the square

static TamaGo *core = nullptr;
// The Tamagotchi Connection v3 (17 December 2026) is a 6502 too, but a different chip (SPLB32, registers in zero page): its own small core,
// v3_core.c. When it runs, `core` stays null and `v3` is the game; the app around it (saves, sound, keys, screen) is this file's.
static V3 *v3 = nullptr;
static bool isV3 = false;
// Petting (petPoll below): while the scene is on, the picture is petPicture instead of the game's.
static TamagoPet *pet = nullptr;
static bool petOn = false;
static uint8_t *petPicture = nullptr;  // TAMAGO_W * TAMAGO_H, after *pet
static uint8_t *windowCopy = nullptr;  // internal RAM for the bank window (see tamagoStart)
static uint8_t *romImage = nullptr;
static uint32_t romBytes = ROM_BYTES_TAMAGO;
static TgModel romModel = TG_MODEL_TAMAGO;
static uint64_t soundStartUs = 0;
static bool resyncWanted = true;
static uint64_t statRenderUs = 0, statLostUs = 0;  // for speedStats
static bool testMode = false;            // the factory test is running: the game's own state waits in its .sav
static uint32_t forcedKeysUntil = 0;     // keys held for the toy regardless of the buttons (A+B+C at the test mode's power-on)
static uint8_t forcedKeys = 0;
static uint8_t *leftGame = nullptr;      // the toy is at its own start screen: the game as it was left (what the .sav holds), see startScreenStep
static bool keysWaitRelease = false;     // no key reaches the toy until every key was let go once
// The Uratama (Ura Jinsei Enjoy! Tamagotchi Plus) runs here too: another 6502 chip with its own core (uratama/ura_core.h), the same
// screen layout (its 32 x 30 picture in the middle of the 48 x 31 one, eight times, ten icons) and the same .sav handling. Only the Tama-Go
// has figures, a test mode and a start-screen choice; the Uratama has none of those here.
static Ura *ura = nullptr;
static bool romIsUra = false;
constexpr uint32_t ROM_BYTES_URATAMA = URA_ROM_SIZE;  // 512 KB

// ---- colours: a pale green LCD ----------------------------------------------------------------------------------------------------

static uint16_t rgb(int r, int g, int b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
uint16_t tamagoColour(int shade) {
  return tamagoColour(shade, MonoLcd::current.theme);
}
uint16_t tamagoColour(int shade, uint8_t theme) {
  static const uint16_t PALETTE[4] = {rgb(206, 218, 176), rgb(148, 164, 128), rgb(84, 100, 82), rgb(26, 32, 28)};
  if (romIsUra) {  // the real Uratama: blue dots on a grey-white panel (uratama/ura_face.h)
    static const uint16_t URA[4] = {URA_FACE_PANEL, 0, 0, URA_FACE_INK};
    if ((shade & 3) == 1 || (shade & 3) == 2)
      return uiBlend(URA_FACE_PANEL, URA_FACE_INK, (shade & 3) == 1 ? 5 : 11);
    return URA[shade & 3];
  }
  if (theme)
    return MonoLcd::colour(theme, shade);
  return PALETTE[shade & 3];
}
const uint16_t *tamagoFace() {
  return romIsUra ? URA_FACE : nullptr;
}

// ---- the ten icons: five above the picture, five below ------------------------------------------------------------------------------
// On the toy they are printed on the LCD glass (the ROM only switches them on and off), so the art is not in the ROM. Which icon does what was
// found by selecting each one and looking at the screen it opens (docs/notes/tamago.md, friends.md).
// The Tama-Go and the Friends have a set each (tamago_icons.h), 48 x 48 with soft edges: the size they have on the panel, as smooth as the
// print on the real glass. They are reduced from Bandai's own drawings of the icons: the Friends' from the labelled picture on page 1 of its
// instruction manual, the Tama-Go's from the labelled diagram of its Quick Start Guide (26 November 2026). Until then they were the 20 x 20
// icon art of the Paramix Tama-Go / Friends emulator, drawn double: the owner wanted a set not taken from it, and not blocky.

void tamagoIcons(uint8_t *shades) {
  if (romIsUra) {
    if (ura) {
      ura_icons(ura, shades);
      for (int i = 0; i < TAMAGO_ICONS; i++)
        shades[i] = shades[i] ? 3 : 0;
    } else {
      memset(shades, 0, TAMAGO_ICONS);
    }
    return;
  }
  if (v3)
    v3_icons(v3, shades);
  else if (core)
    tg_icons(core, shades);
  else
    memset(shades, 0, TAMAGO_ICONS);
}

const uint8_t *tamagoIconRow(int icon, int row) {
  if (romIsUra)
    return ura_icon_row(icon, row);  // from BrickEmuPy's drawing of the Uratama's face (uratama/ura_tables.h)
  if (isV3)
    return V3_ICON_ART[icon][row];
  return TAMAGO_ICON_SETS[romModel == TG_MODEL_FRIENDS][icon][row];
}

// ---- ROM ----------------------------------------------------------------------------------------------------------------------------

// 1 = Tama-Go (640 KB, reset $CC00, NMI $D26B at 3FFA), 2 = Tamagotchi Friends (768 KB, reset $CC00, NMI $D224 at FFFA),
// 3 = Uratama (512 KB, NMI $DFED, reset $C800, IRQ $DFB5 at 7FFA), 4 = Tamagotchi Connection v3 (512 KB, NMI $E247, reset $C800,
// IRQ $E20B at 7FFA), 0 = none of them.
static int romKind(File &f, size_t size) {
  uint8_t vectors[6] = {0};
  if (size == ROM_BYTES_URATAMA) {  // (the same size as the v3's: V3_ROM_SIZE)
    uint8_t head[16] = {0};
    f.seek(0x7FFA);
    f.read(vectors, 6);
    if (vectors[0] == 0xED && vectors[1] == 0xDF && vectors[2] == 0x00 && vectors[3] == 0xC8 && vectors[4] == 0xB5 && vectors[5] == 0xDF)
      return 3;
    return v3_looks_like_rom(head, vectors, (uint32_t)size) ? 4 : 0;
  }
  if (size == ROM_BYTES_TAMAGO) {
    f.seek(0x3FFA);
    f.read(vectors, 6);
    return (vectors[2] == 0x00 && vectors[3] == 0xCC && vectors[0] == 0x6B && vectors[1] == 0xD2) ? 1 : 0;
  }
  if (size == ROM_BYTES_FRIENDS) {
    f.seek(0xFFFA);
    f.read(vectors, 6);
    return (vectors[2] == 0x00 && vectors[3] == 0xCC && vectors[0] == 0x24 && vectors[1] == 0xD2) ? 2 : 0;
  }
  return 0;
}

bool tamagoLooksLikeRom(File &f, size_t size) {
  return romKind(f, size) != 0;
}

bool tamagoIsFriendsRom(File &f, size_t size) {
  return romKind(f, size) == 2;
}

const char *tamagoRomDevice(File &f, size_t size) {
  const int kind = romKind(f, size);
  return kind == 4 ? "v3" : kind == 3 ? "uratama" : kind == 2 ? "friends" : "tamago";
}

bool tamagoIsUratama() {
  return romIsUra;
}

bool tamagoCanPet() {
  return core && core->draw_at;
}

const uint8_t *tamagoRom(uint32_t *bytes) {
  *bytes = romImage ? romBytes : 0;
  return romImage;
}

uint8_t *tamagoRam(uint32_t *bytes) {
  *bytes = v3 ? sizeof v3->ram : ura ? sizeof ura->ram : core ? sizeof core->ram : 0;
  if (testMode || leftGame)
    return nullptr;
  return v3 ? v3->ram : ura ? ura->ram : core ? core->ram : nullptr;
}

bool tamagoHasFigures() {
  return romModel == TG_MODEL_TAMAGO && !romIsUra && !isV3;
}

bool tamagoRomLoad(File &f, size_t size) {
  const int kind = romKind(f, size);
  romIsUra = kind == 3;
  isV3 = kind == 4;
  romModel = kind == 2 ? TG_MODEL_FRIENDS : TG_MODEL_TAMAGO;
  romBytes = (uint32_t)size;
  if (!romImage)
    romImage = (uint8_t *)heap_caps_malloc(TG_ROM_MAX, MALLOC_CAP_SPIRAM);
  if (!romImage)
    return false;
  f.seek(0);
  size_t done = 0;
  while (done < size) {
    const size_t got = f.read(romImage + done, min<size_t>(size - done, 16384));
    if (!got)
      return false;
    done += got;
    boardLoadingProgress(gfx, 20 + (int)(done * 75 / size));  // the loading screen's bar (romcard.cpp put it up): 20 to 95 %
  }
  return true;
}

// ---- sound: the game plays a square wave by writing +A / -A to the sound register once per timer-0 interrupt ---------------------

static inline double wallSeconds() {
  return (esp_timer_get_time() - soundStartUs) / 1e6;
}

// The toy's own clock for its sounds: its CPU cycles, set against the board's clock when the game (re)starts and moved on by the time
// it lost. A note used to be stamped with the board's clock at the moment the core happened to run it, so a pause of the core (the
// screen coming on for a call took 0.8 s) held a note on and squeezed the next ones together (COM6, 26 November). Stamped in the toy's
// time they keep their lengths; the sound plays 400 ms behind while the screen is dark, which covers such a pause.
static double toyOffset = 0;
static inline double toySeconds(const TamaGo *c) {
  return toyOffset + (double)c->cycles / TG_CLOCK_HZ;
}

static void publishTone(double t, float hz, uint8_t on) {
  auto *ev = &E->tone_ev[E->tone_ev_w % TONE_EV_N];
  ev->cyc = 0;
  ev->t = t;
  ev->freq = hz;
  ev->duty = 0.5f;
  ev->on = on;
  E->tone_ev_w++;
}

// The notes wait SOUND_LOOKAHEAD of toy time before the sound task gets them, so a note can be judged by what follows it: pressing B on a
// game in the GAME menu starts the confirm beep (554 Hz) and 26 ms later the game's start-up tune cuts it off. On the real toy that 16 ms
// low blip is not heard under the tune; on the board it was a beep at the same moment as the tune (the user, 26 November). Dropped: a note
// shorter than 20 ms whose next note (pitch glitches of a few ms aside) starts within 15 ms and lasts 21 ms or more. Key beeps (notes of
// 17 to 19 ms one after another) and melodies keep every note. The sound follows that much further behind (tamagoLoop, E->emu_secs).
constexpr double SOUND_LOOKAHEAD = 0.060;
struct PendingTone {
  double t;
  float hz;
  uint8_t on;
};
static PendingTone pendingTones[48];
static int pendingCount = 0;

static void pushTone(double t, float hz, uint8_t on) {
  if (pendingCount == (int)(sizeof pendingTones / sizeof pendingTones[0])) {  // full (should not happen): the oldest goes as it is
    publishTone(pendingTones[0].t, pendingTones[0].hz, pendingTones[0].on);
    memmove(pendingTones, pendingTones + 1, (pendingCount - 1) * sizeof pendingTones[0]);
    pendingCount--;
  }
  pendingTones[pendingCount++] = {t, hz, on};
}

// Is the note starting at pendingTones[i] one nobody would hear? `now`: the toy's time, for a note still sounding.
static bool inaudibleNote(int i, double now) {
  const double end = i + 1 < pendingCount ? pendingTones[i + 1].t : now;
  if (i + 1 >= pendingCount)
    return false;  // still sounding: not short
  if (end - pendingTones[i].t < 0.004)
    return true;  // a pitch glitch: the game sets the next pitch a moment before the note
  if (end - pendingTones[i].t >= 0.020)
    return false;
  for (int k = i + 1; k < pendingCount; k++) {
    if (!pendingTones[k].on)
      continue;
    const double kEnd = k + 1 < pendingCount ? pendingTones[k + 1].t : now;
    if (kEnd - pendingTones[k].t < 0.004)
      continue;
    return pendingTones[k].t - end < 0.015 && kEnd - pendingTones[k].t >= 0.021;
  }
  return false;
}

// Passes on every note that has waited long enough (all of them with `all`).
static void flushTones(double now, bool all) {
  int n = 0;
  while (n < pendingCount && (all || now - pendingTones[n].t >= SOUND_LOOKAHEAD)) {
    const PendingTone &p = pendingTones[n];
    if (!(p.on && inaudibleNote(n, now)))
      publishTone(p.t, p.hz, p.on);
    n++;
  }
  if (n) {
    memmove(pendingTones, pendingTones + n, (pendingCount - n) * sizeof pendingTones[0]);
    pendingCount -= n;
  }
}

// A note ends when the game stops flipping the wave, not only when it writes 0: between the notes of a melody it just stops (the timer-0
// interrupt no longer writes), leaving the last level on the register, and every note rang on until the next one began. The real toy
// is silent there: its melodies go beep, gap, beep (the user's video of a real Tama-Go beside the board, 26 November). T7Emu does the
// same from the game's own sound state ("notes rang on after their envelope", Paramix-Studio/t7/README.md).
static bool toneOn = false;
static float toneHz = 0;
static uint64_t lastSoundWrite = 0;  // CPU cycle of the game's last write to the sound register
static uint32_t lastSoundPeriod = 0;

static void endToneIfQuiet(uint64_t nowCycles) {
  if (!toneOn)
    return;
  const uint64_t quiet = max<uint64_t>(3ull * lastSoundPeriod, TG_CLOCK_HZ / 500);  // three flips missed, at least 2 ms
  if (nowCycles - lastSoundWrite > quiet) {
    pushTone(toyOffset + (double)(lastSoundWrite + lastSoundPeriod) / TG_CLOCK_HZ, toneHz, 0);  // silent from the flip that did not come
    toneOn = false;
  }
}

static void onSound(TamaGo *c, uint8_t value) {
  endToneIfQuiet(c->cycles);
  const uint32_t period = 0x10000u - c->t0pre;  // CPU cycles between two interrupts: the wave flips every one
  lastSoundWrite = c->cycles;
  lastSoundPeriod = period;
  if (value) {
    const float hz = period ? (float)TG_CLOCK_HZ / (2.0f * (float)period) : 0.0f;
    if (hz < 60.0f || hz > 12000.0f)
      return;
    if (!toneOn || fabsf(hz - toneHz) > toneHz * 0.02f) {
      pushTone(toySeconds(c), hz, 1);
      toneOn = true;
      toneHz = hz;
    }
  } else if (toneOn) {
    pushTone(toySeconds(c), toneHz, 0);
    toneOn = false;
  }
}

// The v3 says outright what each of its two sound channels plays (v3_core.c tone_update): a pitch and a volume, or silence. The board
// has one voice: the channel that changed last is the one heard, and the sound stops when the channel playing goes quiet.
static int v3Channel = -1;
static inline double v3Seconds(const V3 *c) {
  return toyOffset + (double)c->cycles / V3_CLOCK_HZ;
}
static void onV3Tone(V3 *c, int channel, uint32_t hz, uint8_t volume) {
  const bool on = hz >= 60 && hz <= 12000 && volume;
  if (on) {
    if (!toneOn || v3Channel != channel || fabsf((float)hz - toneHz) > toneHz * 0.02f) {
      pushTone(v3Seconds(c), (float)hz, 1);
      toneOn = true;
      toneHz = (float)hz;
      v3Channel = channel;
    }
  } else if (toneOn && v3Channel == channel) {
    pushTone(v3Seconds(c), toneHz, 0);
    toneOn = false;
    v3Channel = -1;
  }
}

// ---- figures ------------------------------------------------------------------------------------------------------------------------

static char figurePath[FIGURE_PATH_MAX] = "";
static File figureFile;
static bool figureOpen = false;
// One figure put in place of another: the toy only notices when its stage was empty for more than a second (with less it played the old
// figure's games with the new one's pictures), so the new one goes on this much toy time after the old one left. 0: nothing waits.
constexpr int64_t FIGURE_SWAP_US = 3000000;
static int64_t figureAwayUs = 0;
static char leftFigure[FIGURE_PATH_MAX] = "";  // the figure on the stage in the game that waits behind the start screen (leftGame)
static FigurePieces figurePieces;

static const char *figureKey() {
  static char key[16];
  snprintf(key, sizeof key, "tgf%08x", (unsigned)game.hash);
  return key;
}

static void figureRead(void *, uint32_t offset, uint8_t *buffer, uint32_t count);

// The open figure onto the toy's stage: at once, or after a while with nothing there when it takes another figure's place.
static void figureOntoStage(bool swapped) {
  figureAwayUs = swapped ? FIGURE_SWAP_US : 0;
  if (swapped)
    tg_remove_figure(core);
  else
    tg_insert_figure(core, figureRead, nullptr, (uint32_t)figureFile.size(), FIGURE_CD_PINS);
}

// The core asks for bytes of the figure's ROM.
static void figureRead(void *, uint32_t offset, uint8_t *buffer, uint32_t count) {
  if (!figureOpen) {
    memset(buffer, 0xFF, count);
    return;
  }
  figurePieces.read(offset, buffer, count, [](uint32_t from, uint8_t *into) {
    return figureFile.seek(from) ? (uint32_t)figureFile.read(into, FIGURE_PIECE) : 0u;
  });
}

static void closeFigure() {
  if (figureOpen)
    figureFile.close();
  figureOpen = false;
  figurePieces.clear();
}

// A figure's ROM starts "xx AA 55" (see the figure files).
static bool looksLikeFigure(File &f) {
  uint8_t head[3];
  f.seek(0);
  return f.size() >= 0x40 && f.read(head, 3) == 3 && head[1] == 0xAA && head[2] == 0x55;
}

bool tamagoInsertFigure(const char *path) {
  if (!core)
    return false;
  File f = SD.open(path, FILE_READ);
  if (!f || f.isDirectory() || !looksLikeFigure(f)) {
    if (f)
      f.close();
    return false;
  }
  for (int n = FIGURE_PIECES; !figurePieces.memory && n; n /= 4) {  // with little memory left fewer pieces do, only slower
    figurePieces.memory = (uint8_t *)heap_caps_malloc(n * FIGURE_PIECE, MALLOC_CAP_SPIRAM);
    figurePieces.count = n;
  }
  if (!figurePieces.memory) {
    f.close();
    return false;
  }
  const bool swapped = figureOpen && strcmp(figurePath, path);
  const bool stillAway = figureAwayUs > 0;  // picked again before the last one was back on
  closeFigure();
  figureFile = f;
  figureOpen = true;
  strlcpy(figurePath, path, sizeof figurePath);
  prefs.putString(figureKey(), figurePath);
  figureOntoStage(swapped || stillAway);
  Serial.printf("[tamago] figure on the stage: %s (%u bytes, %d pieces of it in memory)\n", path, (unsigned)figureFile.size(), figurePieces.count);
  return true;
}

void tamagoRemoveFigure() {
  if (core)
    tg_remove_figure(core);
  figureAwayUs = 0;
  closeFigure();
  free(figurePieces.memory);
  figurePieces.memory = nullptr;
  figurePath[0] = 0;
  prefs.putString(figureKey(), "");
  Serial.println("[tamago] stage is empty");
}

const char *tamagoFigurePath() {
  return figurePath;
}

static void figureDisplayName(const char *file, char *out, size_t size) {
  char name[48];
  romLabelOf(file, name, sizeof name);
  const char *p = name;
  if (*p == '(') {  // "(03)_Tama-Go_Mametchi": the number in front is the figure's place in the set
    const char *close = strchr(p, ')');
    if (close && close[1] == '_')
      p = close + 2;
  }
  if (!strncasecmp(p, "Tama-Go_", 8))
    p += 8;
  strlcpy(out, p, size);
  for (char *c = out; *c; c++) {
    if (*c == '_')
      *c = ' ';
  }
}

static int figureCount, figureFilesSeen;
static FigureEntry *figureOut;
static int figureMax;
static void (*figureProgress)(int seen, int found);

// The folder is read by name (readdir) and only .bin files are opened: SD's openNextFile opens every file it lists, and the card's
// top folder alone holds dozens of games and saves.
static void scanFigureDir(const char *dir, int depth) {
  char full[FIGURE_PATH_MAX + 8];
  snprintf(full, sizeof full, "%s%s", BOARD_SD_MOUNT, strcmp(dir, "/") ? dir : "");
  DIR *d = opendir(full);
  if (!d)
    return;
  char path[FIGURE_PATH_MAX + 64];
  for (const struct dirent *e = readdir(d); e && figureCount < figureMax; e = readdir(d)) {
    const char *name = e->d_name;
    const size_t length = strlen(name);
    if (name[0] == '.')
      continue;
    snprintf(path, sizeof path, "%s/%s", strcmp(dir, "/") ? dir : "", name);
    if (figureProgress)
      figureProgress(++figureFilesSeen, figureCount);
    if (e->d_type == DT_DIR) {
      if (depth > 0 && strlen(path) + 1 < FIGURE_PATH_MAX - 12)
        scanFigureDir(path, depth - 1);
      continue;
    }
    if (length <= 4 || strcasecmp(name + length - 4, ".bin") || strlen(path) >= (size_t)FIGURE_PATH_MAX)
      continue;
    File f = SD.open(path, FILE_READ);
    if (f && f.size() != ROM_BYTES_TAMAGO && f.size() != ROM_BYTES_FRIENDS && looksLikeFigure(f)) {
      FigureEntry &entry = figureOut[figureCount++];
      figureDisplayName(path, entry.name, sizeof entry.name);
      strlcpy(entry.path, path, sizeof entry.path);
      const uint32_t kb = (uint32_t)(f.size() / 1024);
      if (kb >= 1024)
        snprintf(entry.tag, sizeof entry.tag, "%u MB", (unsigned)((kb + 512) / 1024));
      else
        snprintf(entry.tag, sizeof entry.tag, "%u KB", (unsigned)kb);
    }
    if (f)
      f.close();
  }
  closedir(d);
}

int tamagoListFigures(FigureEntry *out, int max, void (*progress)(int seen, int found)) {
  figureCount = figureFilesSeen = 0;
  figureOut = out;
  figureMax = max;
  figureProgress = progress;
  scanFigureDir("/figures", 2);
  scanFigureDir("/dlc/TAMAGO", 2);
  scanFigureDir("/roms/figures", 2);
  scanFigureDir("/roms", 0);
  scanFigureDir("/", 0);
  for (int i = 1; i < figureCount; i++) {  // sorted by name
    FigureEntry key = out[i];
    int j = i - 1;
    while (j >= 0 && strcasecmp(out[j].name, key.name) > 0) {
      out[j + 1] = out[j];
      j--;
    }
    out[j + 1] = key;
  }
  return figureCount;
}

// ---- saved game: two slots beside the ROM, the newer one kept until the next save is whole (cardsave.cpp) ----------------------------

static void uraSave();
void tamagoSave() {
  if (romIsUra) {
    uraSave();
    return;
  }
  if ((!core && !v3) || testMode || leftGame)  // in the test mode and at the toy's start screen the .sav keeps the game as it was left
    return;
  if (!cardReadyForSave())  // the card does not answer (romcard.cpp): the game goes on in memory, the frame shows the card mark
    return;
  const uint32_t size = v3 ? v3_state_size() : tg_state_size();
  uint8_t *blob = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  if (!blob)
    return;
  if (v3)
    v3_state_save(v3, blob);
  else
    tg_state_save(core, blob);
  const int slot = cardSaveWrite(game.path, blob, size);
  char path[BOARD_BESIDE_BYTES];
  cardSavePath(game.path, slot < 0 ? 0 : slot, path, sizeof path);
  if (slot >= 0) {
    if (v3)
      v3->eeprom_dirty = 0;
    else
      core->eeprom_dirty = 0;
    Serial.printf("[tamago] saved %s (ok)\n", path);
    cardSaveDone();
  } else {
    Serial.printf("[tamago] can't write the save: the one before it is kept\n");
    cardSaveFailed("the saved game");
  }
  free(blob);
}

void tamagoWipeSave() {
  Serial.printf("[tamago] %s %s\n", cardSaveWipe(game.path) ? "deleted the saved game of" : "no saved game:", game.path);
}

static bool loadSave() {
  if (romIsUra)
    return cardSaveLoad(game.path, ura_state_size(), [](const uint8_t *state, uint32_t size) { return ura_state_load(ura, state, size) != 0; });
  if (v3)
    return cardSaveLoad(game.path, v3_state_size(), [](const uint8_t *state, uint32_t size) { return v3_state_load(v3, state, size) != 0; });
  return cardSaveLoad(game.path, tg_state_size(), [](const uint8_t *state, uint32_t size) { return tg_state_load(core, state, size) != 0; });
}

bool tamagoPersistStep() {
  return false;
}

// ---- the factory test mode: A+B+C held while the toy powers on. LCD patterns, grey levels, the figure slot ("CASSETTE"), the version,
// the EEPROM ("OK") and the infrared link. It does not write the EEPROM (checked on the PC), and the game comes back from its .sav. ----

bool tamagoInTestMode() {
  return testMode;
}

void tamagoEnterTestMode() {
  if (!core || testMode || romIsUra)   // (not the v3 either: core is null for it)
    return;
  tamagoSave();
  free(leftGame);  // (at the toy's start screen nothing was saved just now: the .sav is the game, and the end of the test brings it back)
  leftGame = nullptr;
  testMode = true;
  tg_reset(core);
  forcedKeys = TG_KEY_A | TG_KEY_B | TG_KEY_C;
  forcedKeysUntil = millis() + 2500;
  resyncWanted = true;
  Serial.println("[tamago] test mode: power-on with A+B+C held (the game is saved and waits)");
}

void tamagoLeaveTestMode() {
  if (!core || !testMode)
    return;
  testMode = false;
  forcedKeysUntil = 0;
  if (!loadSave())
    tg_reset(core);  // no save to go back to: a normal power-on
  resyncWanted = true;
  Serial.println("[tamago] test mode left, the game is back");
}

// ---- the toy's own start screen -----------------------------------------------------------------------------------------------------
// After a power off or a game switch the toy starts as from its reset button, the way the colour games do (the owner, 5 December): its
// start picture, then DOWNLOAD / RESET. The toy's own DOWNLOAD would bring the Tamagotchi back from the EEPROM with the clock at 9:00 AM
// (the toy does not keep the time there) and its timers from zero, so when DOWNLOAD is picked the game is put back as it was left, from
// the copy kept here. RESET is the toy's own: its EEPROM cleared at once, a new egg. A toy that has no game of its own yet (still in its
// set-up) would start over without asking: it gets its game back in the first half second, before its screen shows anything.
// How the choice is told: tg_boot_choice (tamago_core.h); the PC runs are in logs/tamago_restart_1205.

static void startScreenBegin() {
  leftGame = (uint8_t *)heap_caps_malloc(tg_state_size(), MALLOC_CAP_SPIRAM);
  if (!leftGame)
    return;  // no memory for the copy: the game simply goes on
  tg_state_save(core, leftGame);
  tg_reset(core);
  keysWaitRelease = true;  // B turned the device on: that press is not the toy's
}

static void startScreenStep() {
  const TgBoot choice = tg_boot_choice(core);
  if (choice == TG_BOOT_WAITING)
    return;
  if (choice != TG_BOOT_NEW_GAME) {
    if (toneOn) {  // the key's beep ends with the start screen
      pushTone(toySeconds(core), toneHz, 0);
      toneOn = false;
    }
    tg_state_load(core, leftGame, tg_state_size());
    if (figureOpen)  // the state remembers the stage as it was when it was saved: the stage as it is now counts
      figureOntoStage(leftFigure[0] && strcmp(leftFigure, figurePath));  // (another one was picked at the start screen)
    else
      tg_remove_figure(core);
    keysWaitRelease = true;  // the B that picked DOWNLOAD is not the game's
    resyncWanted = true;
  }
  free(leftGame);
  leftGame = nullptr;
  Serial.printf("[tamago] start screen: %s\n", choice == TG_BOOT_NEW_GAME ? "RESET picked, a new game"
                                               : choice == TG_BOOT_DOWNLOAD ? "DOWNLOAD picked, the game is back as it was left"
                                                                            : "the toy has no game of its own yet, the game is back as it was left");
}

// ---- start and loop -----------------------------------------------------------------------------------------------------------------

// One pass of the v3 or the Uratama, `due` us of its time. While its link has the radio on it runs 8 ms at a time with the link looked after in
// between, and it stands still while the other toy's answer is on its way (con_ir.h). Returns the time it stood still: it is not made up for.
constexpr uint32_t LINK_SLICE_US = 8000;
template <typename Run, typename Now>
static uint64_t runWithLink(uint64_t due, Run run, Now now) {
  while (due && toyLinkUp()) {
    if (toyLinkIrHold(now())) {
      toyLinkIrTick(now());
      statLostUs += due;
      return due;
    }
    const uint32_t slice = due < LINK_SLICE_US ? (uint32_t)due : LINK_SLICE_US;
    run(slice);
    toyLinkIrTick(now());
    due -= slice;
  }
  if (due)
    run((uint32_t)due);
  toyLinkIrTick(now());
  return 0;
}

static void v3Start() {
  v3 = (V3 *)heap_caps_calloc(1, sizeof(V3), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);  // touched on every instruction
  if (!v3 || !romImage)
    fatalScreen("no memory for the game");
  v3_init(v3, romImage);
  // The fixed 16 KB (main loop, interrupt handlers) is read for most instructions: a copy in internal RAM, as for the Tama-Go. From
  // PSRAM each instruction cost the board some 290 cycles (0.83 M instructions a second at 240 MHz, 17 December). The banks stay there.
  static uint8_t *fixedCopy = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (fixedCopy) {
    memcpy(fixedCopy, romImage + 0x4000, 0x4000);
    v3_set_fixed_copy(v3, fixedCopy);
  }
  v3->on_tone = onV3Tone;
  const bool resumed = loadSave();  // (the v3 keeps its own game in its EEPROM; the .sav holds that and the clock, as for the Tama-Go)
  v3->rom = romImage;
  v3->on_tone = onV3Tone;
  v3_ir = toyLinkAttach(LINK_FAMILY_V3);
  soundStartUs = esp_timer_get_time() - 1000000;
  Lcd *lcd = &E->lcd;
  lcd->sleep_out = true;
  lcd->disp_on = true;
  lcd->inverted = false;
  lcd->madctl = 0;
  E->stay_awake = true;
  Serial.printf("[tamago] v3 core ready (%s), pc %04x\n", resumed ? "saved game" : "new game", (unsigned)v3->pc);
}

static void uraStart();
void tamagoStart(bool restart) {
  if (romIsUra) {
    uraStart();
    return;
  }
  if (isV3) {
    v3Start();
    return;
  }
  core = (TamaGo *)heap_caps_calloc(1, sizeof(TamaGo), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);  // touched on every instruction
  if (!core || !romImage)
    fatalScreen("no memory for the game");
  tg_init(core, romImage);
  tg_set_model(core, romModel, romImage, romBytes);
  // The fixed 16 KB (main loop, interrupt handlers, vectors) and the 32 KB bank window are read for every instruction: internal RAM, not PSRAM.
  static uint8_t *fixedCopy = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (fixedCopy) {
    memcpy(fixedCopy, tg_fixed_source(core), 0x4000);
    tg_set_fixed_copy(core, fixedCopy);
  }
  if (!windowCopy)
    windowCopy = (uint8_t *)heap_caps_malloc(0x8000, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  tg_set_window_buffer(core, windowCopy);
  core->on_sound = onSound;
  const bool resumed = loadSave();
  if (resumed && restart)
    startScreenBegin();
  toyLinkAttach(romModel == TG_MODEL_FRIENDS ? LINK_FAMILY_FRIENDS : LINK_FAMILY_TAMAGO);
  soundStartUs = esp_timer_get_time() - 1000000;

  String remembered = romModel == TG_MODEL_TAMAGO ? prefs.getString(figureKey(), "") : String("");   // only the Tama-Go has figures
  strlcpy(leftFigure, remembered.c_str(), sizeof leftFigure);
  if (remembered.length() && !tamagoInsertFigure(remembered.c_str())) {
    Serial.printf("[tamago] the figure %s is not on the card any more\n", remembered.c_str());
    prefs.putString(figureKey(), "");
  } else if (!remembered.length() && resumed) {
    tg_remove_figure(core);  // the saved state may remember a figure that is not on the stage
  }

  Lcd *lcd = &E->lcd;  // the panel code looks at these
  lcd->sleep_out = true;
  lcd->disp_on = true;
  lcd->inverted = false;
  lcd->madctl = 0;
  E->stay_awake = true;
  Serial.printf("[tamago] core ready (%s), reset vector %04x\n", leftGame ? "saved game, at the toy's start screen" : resumed ? "saved game" : "new game",
                (unsigned)core->pc);
}

TamagoGeometry tamagoGeometry() {
  if (isV3)  // 32 x 30 drawn 9x = 288 x 270, the icon rows (48 px) in the 57 px left above and below
    return {V3_LCD_W, V3_LCD_H, 9, 5, LCD_PX - 5 - TAMAGO_ICON_PX};
  return {TAMAGO_W, TAMAGO_H, 8, TAMAGO_ICON_TOP, TAMAGO_ICON_BOTTOM};
}

void tamagoPicture(uint8_t *shades) {
  if (romIsUra) {  // 32 x 30 dots, 0 or full, in the middle of the 48 x 31 picture
    memset(shades, 0, TAMAGO_W * TAMAGO_H);
    if (ura) {
      uint8_t dots[URA_W * URA_H];
      ura_picture(ura, dots);
      for (int y = 0; y < URA_H; y++)
        for (int x = 0; x < URA_W; x++)
          shades[y * TAMAGO_W + (TAMAGO_W - URA_W) / 2 + x] = dots[y * URA_W + x] ? 3 : 0;
    }
    return;
  }
  if (v3)
    v3_render(v3, shades);
  else if (petOn)
    memcpy(shades, petPicture, TAMAGO_W * TAMAGO_H);
  else if (core)
    tg_render(core, shades);
  else
    memset(shades, 0, TAMAGO_W * TAMAGO_H);
}

void tamagoCopyPicture(uint16_t *image) {
  uint8_t shades[TAMAGO_W * TAMAGO_H];
  tamagoPicture(shades);
  const TamagoGeometry g = tamagoGeometry();
  // the picture as big as fits 128 wide and 96 high, centred
  const int width = g.w * 96 / g.h < 128 ? g.w * 96 / g.h : 128, height = g.h * width / g.w;
  const int top = (128 - height) / 2, left = (128 - width) / 2;
  for (int y = 0; y < 128; y++) {
    for (int x = 0; x < 128; x++) {
      const int py = y - top, px = x - left;
      image[y * 128 + x] = (py >= 0 && py < height && px >= 0 && px < width) ? tamagoColour(shades[(py * g.h / height) * g.w + px * g.w / width]) : tamagoColour(0);
    }
  }
  uint8_t icons[TAMAGO_ICONS];  // the icon rows at a quarter of the size (12 x 12), above and below the picture
  tamagoIcons(icons);
  for (int i = 0; i < TAMAGO_ICONS; i++) {
    const uint16_t c = icons[i] ? tamagoColour(icons[i]) : uiBlend(tamagoColour(0), tamagoColour(1), 4);
    const int x0 = 14 + (i % TAMAGO_ICONS_PER_ROW) * 22, y0 = i < TAMAGO_ICONS_PER_ROW ? 7 : 128 - 15;
    for (int y = 0; y < TAMAGO_ICON_ART / 4; y++) {
      for (int x = 0; x < TAMAGO_ICON_ART / 4; x++)
        if (iconArtQuarter(tamagoIconRow, i, x, y) >= 12)  // a quarter of the block or more is ink
          image[(y0 + y) * 128 + x0 + x] = c;
    }
  }
}

void tamagoBenchmark() {
  if (v3) {
    Serial.println("[tamago] the speed test is for the Tama-Go / Friends core (the v3 prints its speed every 5 s)");
    return;
  }
  if (!core || romIsUra)
    return;
  TamaGo *copy = (TamaGo *)heap_caps_malloc(sizeof(TamaGo), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!copy) {
    Serial.println("[tamago] no memory for the speed test");
    return;
  }
  for (int pass = 0; pass < 2; pass++) {  // a power-on, then the same toy time continued from the running game
    *copy = *core;
    tg_set_window_buffer(copy, windowCopy);  // the copy shares the window buffer: empty it for each of them
    copy->on_sound = nullptr;
    copy->log = nullptr;
    if (pass == 0)
      tg_reset(copy);
    copy->bank_switches = 0;
    const uint64_t instr0 = copy->instr, cycles0 = copy->cycles, t0 = esp_timer_get_time();
    uint64_t asleep = 0;
    for (int i = 0; i < 300; i++) {  // 3 s of toy time in 10 ms steps
      const uint64_t before = copy->cycles;
      tg_run(copy, TG_CLOCK_HZ / 100);
      if (copy->sleeping)
        asleep += copy->cycles - before;
    }
    const double wall = (esp_timer_get_time() - t0) / 1e6, toy = (copy->cycles - cycles0) / (double)TG_CLOCK_HZ;
    const uint64_t instr = copy->instr - instr0;
    Serial.printf("[tamago] speed test (%s): %.2f s of toy time in %.2f s = %.2fx real, %llu instructions, %.2f us each, asleep %.0f%%, %u bank switches, %u MHz\n",
                  pass == 0 ? "power-on" : "the game", toy, wall, toy / wall, (unsigned long long)instr, instr ? wall * 1e6 / instr : 0.0,
                  100.0 * asleep / (copy->cycles - cycles0), (unsigned)copy->bank_switches, (unsigned)getCpuFrequencyMhz());
  }
  free(copy);
  tg_set_window_buffer(core, windowCopy);
  resyncWanted = true;
}

// Every 5 s: how much toy time ran per wall second (1.00 = real speed) and where the wall time went.
static void speedStats(uint64_t runStartUs, uint64_t cyclesRun, uint64_t instrRun) {
  static uint64_t windowStart = 0, cycles = 0, runUs = 0, instr = 0, busyUs = 0, busyInstr = 0, busyCycles = 0;
  const uint64_t now = esp_timer_get_time();
  if (!windowStart)
    windowStart = now;
  cycles += cyclesRun;
  runUs += now - runStartUs;
  instr += instrRun;
  if (instrRun > 2000) {  // a pass where the toy was awake: the core's own speed
    busyUs += now - runStartUs;
    busyInstr += instrRun;
    busyCycles += cyclesRun;
  }
  const uint64_t span = now - windowStart;
  if (span < 5000000)
    return;
  Serial.printf("[tamago] speed %.2f  core %.0f%%  render %.0f%%  lost %.0f ms  %.2f M instr/s  awake: %.2f M instr/s = %.2fx real  %u MHz\n",
                (double)cycles / TG_CLOCK_HZ / (span / 1e6), 100.0 * runUs / span, 100.0 * statRenderUs / span, statLostUs / 1000.0,
                instr / (span / 1e6) / 1e6, busyUs ? busyInstr / (double)busyUs : 0.0,
                busyUs ? (double)busyCycles / TG_CLOCK_HZ / (busyUs / 1e6) : 0.0, (unsigned)getCpuFrequencyMhz());
  if (figureOpen)
    Serial.printf("[tamago] figure: %u card reads\n", (unsigned)figurePieces.reads);
  figurePieces.reads = 0;
  displayPrintPictures();
  windowStart = now;
  cycles = runUs = instr = busyUs = busyInstr = busyCycles = statRenderUs = statLostUs = 0;
}

// ---- the packet link: the "Tamaemu Multiplayer" page passes the game's infrared packets between this toy and a pretend one -------------
// Y1 / Y0 turn it on / off. While it is on, a packet the game sends is printed as "[tglink] tx <64 hex>", "[tglink] polling 1/0" says whether
// the game is on its connection screen (asking its receiver), and Z<64 hex> hands the game a packet from the other side (only when it is asking).
// With it off the packets go to another device over the radio (toy_link.h).
static bool linkWasPolling = false, webLink = false;

void tamagoLinkSet(bool on) {
  if (!core || romIsUra)
    return;
  webLink = on;
  toyLinkStop();
  tg_link_enable(core, on);
  linkWasPolling = false;
  Serial.printf("[tglink] %s\n", core->link_on ? "on" : on ? "not for this game" : "off");
}

void tamagoLinkGive(const char *hex) {
  uint8_t bytes[64];
  const size_t n = strlen(hex) / 2;
  if (!core || !webLink || !core->link_on || n < 1 || n > sizeof bytes) {
    Serial.println("[tglink] rx refused");
    return;
  }
  for (size_t i = 0; i < n; i++) {
    char two[3] = {hex[i * 2], hex[i * 2 + 1], 0};
    bytes[i] = (uint8_t)strtoul(two, nullptr, 16);
  }
  if (!tg_link_polling(core, TG_CLOCK_HZ * 3 / 2)) {
    Serial.println("[tglink] rx dropped (the game is not on its connection screen)");
    return;
  }
  if (core->model == TG_MODEL_FRIENDS) {   // the Friends takes its link a byte at a time
    for (size_t i = 0; i < n; i++)
      tg_link_give_byte(core, bytes[i]);
  } else if (n == 32) {
    tg_link_give(core, bytes);
  } else {
    Serial.println("[tglink] rx refused (a Tama-Go packet is 32 bytes)");
    return;
  }
  Serial.println("[tglink] rx ok");
}

static void linkPump() {
  if (testMode) {
    toyLinkStop();
    return;
  }
  if (!webLink) {
    toyLinkPacketTick(core);
    return;
  }
  if (!core->link_on)
    return;
  char line[160] = "[tglink] tx ";
  if (core->model == TG_MODEL_FRIENDS) {   // up to 32 bytes the game sent since the last pass
    int n = 0, b;
    while (n < 32 && (b = tg_link_take_byte(core)) >= 0)
      sprintf(line + 12 + n++ * 2, "%02x", b);
    if (n)
      Serial.println(line);
  } else {
    uint8_t pkt[32];
    if (tg_link_take(core, pkt)) {
      for (int i = 0; i < 32; i++)
        sprintf(line + 12 + i * 2, "%02x", pkt[i]);
      Serial.println(line);
    }
  }
  const bool polling = tg_link_polling(core, TG_CLOCK_HZ * 3 / 2);
  if (polling != linkWasPolling) {
    linkWasPolling = polling;
    Serial.printf("[tglink] polling %d\n", polling ? 1 : 0);
  }
}

// The v3's pass: the same timing, keys, screen and saves as the Tama-Go's below, without its start screen, test mode, figures and link.
static void v3Loop() {
  static uint64_t lastUs = 0, lastKeyPollUs = 0, lastRenderUs = 0, behindUs = 0;
  static uint32_t keyHeldUntil[3] = {0, 0, 0};
  static uint8_t keysDown = 0;
  static uint32_t lastSaveMs = 0;

  const uint64_t now = esp_timer_get_time();
  if (resyncWanted || !lastUs) {
    if (lastUs)
      flushTones(v3Seconds(v3), true);
    lastUs = now;
    behindUs = 0;
    resyncWanted = false;
    toyOffset = wallSeconds() - (double)v3->cycles / V3_CLOCK_HZ;
  }
  uint64_t due = now - lastUs + behindUs;
  if (due > CATCH_UP_MAX_US) {
    statLostUs += due - CATCH_UP_MAX_US;
    toyOffset += (due - CATCH_UP_MAX_US) / 1e6;
    due = CATCH_UP_MAX_US;
  }
  behindUs = due > RUN_MAX_US ? due - RUN_MAX_US : 0;
  if (due > RUN_MAX_US)
    due = RUN_MAX_US;
  lastUs = now;

  const uint32_t ms = millis();
  const bool dark = displayMonoScreenTick();
  const uint8_t tapped = buttonsForGame();
  uint8_t held = 0;
  for (int i = 0; i < 3; i++) {
    if ((tapped & (1 << i)) && !(keysDown & (1 << i)) && (int32_t)(keyHeldUntil[i] - ms) <= 0)
      keyHeldUntil[i] = ms + KEY_HOLD_MS;
    if ((tapped & (1 << i)) || (int32_t)(keyHeldUntil[i] - ms) > 0)
      held |= (uint8_t)(1 << i);
  }
  keysDown = held;
  if (keysWaitRelease) {
    keysWaitRelease = held != 0;
    held = 0;
  }
  v3_set_keys(v3, held);  // A, B, C = left, middle, right: the same bits
  const uint64_t cyclesBefore = v3->cycles, instrBefore = v3->instr, runStartUs = esp_timer_get_time();
  toyOffset += runWithLink(due, [](uint32_t us) { v3_run(v3, us * (V3_CLOCK_HZ / 1000000u)); }, [] { return v3->cycles; }) / 1e6;
  flushTones(v3Seconds(v3), false);
  const bool keptUp = esp_timer_get_time() - runStartUs <= due + LATE_OK_US && !behindUs;  // (see the Tama-Go loop)
  E->emu_secs = v3Seconds(v3) - SOUND_LOOKAHEAD;
  // speedStats counts in Tama-Go cycles: the v3's master clock is half of that rate
  speedStats(runStartUs, (v3->cycles - cyclesBefore) * (TG_CLOCK_HZ / V3_CLOCK_HZ), v3->instr - instrBefore);

  if (now - lastKeyPollUs > 12000) {
    batteryMeterTick();
    lastKeyPollUs = now;
    uint8_t pressed;
    buttonsPoll(&pressed);
  }
  if (menuCheckHold())
    resyncWanted = true;
  if (now - lastRenderUs > 33000) {
    lastRenderUs = now;
    const uint64_t renderStartUs = esp_timer_get_time();
    renderLcd(false);
    statRenderUs += esp_timer_get_time() - renderStartUs;
  }
  if (v3->crashed) {
    static bool told = false;
    if (!told) {
      told = true;
      Serial.printf("[tamago] v3: unknown opcode %02x at %04x (bank %u)\n", v3->crash_op, v3->crash_pc, v3->bank);
    }
  }
  if (ms - lastSaveMs > SAVE_EVERY_MS || cardSaveWaits()) {
    lastSaveMs = ms;
    tamagoSave();
  }
  powerMonoStep(dark, keptUp);
}

static void uraLoop();
// ---- petting: a tap in its room and it comes to the glass (tamago/tamago_petting.h has the scene) --------------------------------------
// The Tama-Go and the Friends. The toy goes on underneath with no key pressed. A and B send the Tamagotchi home, C ends the scene at once. The
// touch chip is awake only while the toy's screen is lit, as for the classics' knock sensor (e0c6.cpp) and the Meets (meets.cpp petPoll).
static void petOver() {
  petOn = false;
  tg_pet_stop(core);
  buttonsClear();
  buttonsSwallowUntilReleased(7);
  Serial.printf("[pet] back in the room: happy %d times, hearts +%d\n", pet->given, pet->points);
}

static void petPoll(bool lit) {
  constexpr uint32_t CHIP_WAKE_MS = 150, TAP_MOST_MS = 450, HOLD_MS = 600, LIFTED_MS = 120;
  if (!PETTING_FEATURE || !touchAvailable() || !core->draw_at || testMode || leftGame)
    return;
  static bool chipAwake = false, wasDown = false, used = false;
  static uint32_t chipReadyAt = 0, downAt = 0, lastSeen = 0;
  static int x = 0, y = 0;
  const uint32_t ms = millis();
  if (!lit) {
    if (petOn)
      petOver();
    if (chipAwake)
      touchSleep();
    chipAwake = wasDown = false;
    return;
  }
  if (!chipAwake) {
    touchWake();  // a reset pulse: it answers CHIP_WAKE_MS later
    chipAwake = true;
    chipReadyAt = ms + CHIP_WAKE_MS;
    return;
  }
  if ((int32_t)(ms - chipReadyAt) < 0)
    return;
  int px, py;
  const bool down = displayGameTouch(&px, &py) && px >= LCD_X0 && px < LCD_X0 + LCD_PX && py >= LCD_Y0 && py < LCD_Y0 + LCD_PX;
  if (down) {
    x = (px - LCD_X0) * 128 / LCD_PX;
    y = (py - LCD_Y0) * 128 / LCD_PX;
    lastSeen = ms;
    buttonsNoteActivity();  // the screen stays lit as after a key
  }
  if (petOn) {
    const uint8_t keys = buttonsHeld();
    const int did = tg_pet_step(core, pet, ms, down, x, y, keys & 4 ? 1 : keys ? 2 : 0);
    if (pet->tune) {
      pettingTune(pet->tune);
      pet->tune = 0;
    }
    if (did & TPET_HAPPIER)
      Serial.printf("[pet] happy: %d\n", pet->given);
    if (did & TPET_OVER)
      petOver();
    else if (did & TPET_DREW)
      memcpy(petPicture, pet->frame, TAMAGO_W * TAMAGO_H);
    used = true;  // the finger that is still there now does not start the next one
    return;
  }
  if (!down && wasDown && ms - lastSeen < LIFTED_MS)  // the chip lost it for a moment
    return;
  if (down && !wasDown)
    downAt = ms;
  const bool asked = !used && !boardReplayDrawing() && ((!down && wasDown && lastSeen - downAt <= TAP_MOST_MS) || (down && wasDown && ms - downAt >= HOLD_MS));
  if (!down)
    used = false;
  wasDown = down;
  if (!asked)
    return;
  used = down;
  if (!pet && !(pet = (TamagoPet *)heap_caps_calloc(1, sizeof(TamagoPet) + TAMAGO_W * TAMAGO_H, MALLOC_CAP_SPIRAM)))
    return;
  petPicture = (uint8_t *)(pet + 1);
  const int can = tg_pet_can(core, pet);
  if (can == TPET_CAN && tg_pet_start(core, pet, ms, esp_random())) {
    memcpy(petPicture, pet->room, TAMAGO_W * TAMAGO_H);  // the game's picture as it is, until the scene's first
    petOn = true;
    buttonsClear();
  } else if (can == TPET_CANNOT) {
    pettingTune(TPET_TUNE_CANNOT);
  }
  Serial.printf("[pet] tap: %s\n", petOn ? "it comes" : can == TPET_CANNOT ? "it can't come now" : "not in its room");
}


// The Driving race of the Kuromametchi figure steers right for as long as C is held, and a long bend opened the menu in the middle of it
// (GitHub issue 11). While that race is on, a held C is the game's alone; the hold it ends with does not open the menu either: C has to be
// let go first. The toy keeps the number of the scene it is playing at $23, and the race is the only one of all the figures' with this one
// (15 figures compared on the PC, 30 December 2026). It ends by itself, driven or not, so the menu is never away for long.
static bool holdIsTheGames() {
  constexpr uint8_t SCENE_AT = 0x23, SCENE_DRIVING = 0x3B;
  static bool steering = false;
  if (!(buttonsHeld() & KEY_C))
    steering = false;
  else if (core->model == TG_MODEL_TAMAGO && core->figure_in && core->ram[SCENE_AT] == SCENE_DRIVING)
    steering = true;
  return steering;
}
void tamagoLoop() {
  if (romIsUra) {
    uraLoop();
    return;
  }
  if (v3) {
    v3Loop();
    return;
  }
  static uint64_t lastUs = 0, lastKeyPollUs = 0, lastRenderUs = 0;
  static uint32_t keyHeldUntil[3] = {0, 0, 0};
  static uint8_t keysDown = 0;
  static uint32_t lastSaveMs = 0;

  const uint64_t now = esp_timer_get_time();
  static uint64_t behindUs = 0;  // toy time still to run from earlier passes
  if (resyncWanted || !lastUs) {
    if (core && lastUs)
      flushTones(toySeconds(core), true);  // what was waiting goes out before the toy's clock starts again
    lastUs = now;
    behindUs = 0;
    resyncWanted = false;
    toyOffset = wallSeconds() - (double)core->cycles / TG_CLOCK_HZ;  // the toy's clock starts again from now
  }
  uint64_t due = now - lastUs + behindUs;
  if (due > CATCH_UP_MAX_US) {  // far behind (a long card write): the toy simply loses that time
    statLostUs += due - CATCH_UP_MAX_US;
    toyOffset += (due - CATCH_UP_MAX_US) / 1e6;  // its clock stays with the board's
    due = CATCH_UP_MAX_US;
  }
  // A short fall behind is run in the next passes instead of dropped: dropped, it stretched the note playing then (the first of a call,
  // 275 ms longer) and the toy's clock fell back a little each time.
  behindUs = due > RUN_MAX_US ? due - RUN_MAX_US : 0;
  if (due > RUN_MAX_US)
    due = RUN_MAX_US;
  lastUs = now;

  const uint32_t ms = millis();
  const bool dark = displayMonoScreenTick();  // before the keys: a key that wakes the screen is not the game's
  petPoll(!dark && pettingOn());
  const uint8_t tapped = petOn ? (buttonsForGame(), 0) : buttonsForGame();  // (none for the toy while its Tamagotchi is at the glass)
  // A key is down while it is held, and a quick tap at least KEY_HOLD_MS from when it went down (as for the first-generation toys,
  // e0c6.cpp). The minimum used to restart on every pass while the key was held, so each key was let go 120 ms late: presses less
  // than 200 ms apart ran into one another and only the first counted (26 November).
  uint8_t held = 0;
  for (int i = 0; i < 3; i++) {
    if ((tapped & (1 << i)) && !(keysDown & (1 << i)) && (int32_t)(keyHeldUntil[i] - ms) <= 0)
      keyHeldUntil[i] = ms + KEY_HOLD_MS;  // a new press
    if ((tapped & (1 << i)) || (int32_t)(keyHeldUntil[i] - ms) > 0)
      held |= (uint8_t)(1 << i);
  }
  keysDown = held;
  if (keysWaitRelease) {
    keysWaitRelease = held != 0;
    held = 0;
  }
  if (leftGame && core->cycles < TG_BOOT_CYCLES)
    held = 0;  // the toy is still starting: a key cannot have picked anything yet (tg_boot_choice)
  if (forcedKeysUntil && (int32_t)(forcedKeysUntil - ms) > 0)
    held |= forcedKeys;
  else
    forcedKeysUntil = 0;
  tg_set_keys(core, held);
  const uint64_t cyclesBefore = core->cycles, instrBefore = core->instr, runStartUs = esp_timer_get_time();
  tg_run(core, (uint32_t)(due * (TG_CLOCK_HZ / 1000000u)));
  if (figureAwayUs > 0 && (figureAwayUs -= (int64_t)due) <= 0)
    figureOntoStage(false);
  if (leftGame)
    startScreenStep();
  endToneIfQuiet(core->cycles);  // a note whose wave stopped in this pass and nothing written since
  flushTones(toySeconds(core), false);
  // Kept up: nothing left owed and this pass at most LATE_OK_US slower than the toy time it ran. A pass is often a little slower: at
  // 80 MHz the toy's short wake-ups (twice a second on the set-clock / BIRTHDAY screen, to blink a digit) took 8-10 ms for 5 ms of toy
  // time, the next pass catches it up, but counted as "behind" it put the clock back to 240 MHz for 4 s every few seconds with the
  // board 4 % busy (COM7, 15 December). A toy that really cannot keep up at 80 MHz owes more every pass and soon passes the margin.
  const bool keptUp = esp_timer_get_time() - runStartUs <= due + LATE_OK_US && !behindUs;
  linkPump();
  E->emu_secs = toySeconds(core) - SOUND_LOOKAHEAD;  // the audio task follows this clock: the toy's, as its notes are stamped, behind by what they wait
  speedStats(runStartUs, core->cycles - cyclesBefore, core->instr - instrBefore);

  if (now - lastKeyPollUs > 12000) {
    batteryMeterTick();
    lastKeyPollUs = now;
    uint8_t pressed;
    buttonsPoll(&pressed);
  }
  if (!holdIsTheGames() && menuCheckHold())
    resyncWanted = true;
  if (now - lastRenderUs > 33000) {
    lastRenderUs = now;
    const uint64_t renderStartUs = esp_timer_get_time();
    renderLcd(false);
    statRenderUs += esp_timer_get_time() - renderStartUs;
  }
  if (core->crashed) {
    static bool told = false;
    if (!told) {
      told = true;
      Serial.printf("[tamago] unknown opcode %02x at %04x: the toy stopped\n", core->crash_op, core->crash_pc);
    }
  }
  if (ms - lastSaveMs > SAVE_EVERY_MS || cardSaveWaits()) {  // (the card is back after a save that did not reach it: now)
    lastSaveMs = ms;
    tamagoSave();
  }
  powerMonoStep(dark, keptUp);  // rests (delay(1)); with the screen dark, a slower clock and on battery light sleep
}

// ---- the Uratama -------------------------------------------------------------------------------------------------------------------
// Its own core (uratama/ura_core.h) behind the same screen, keys, sound path and saves. The game keeps its Tamagotchi in its 2 KB EEPROM
// and its clock in RAM; the .sav holds the whole machine, so the clock and everything else come back as they were.

static void uraSave() {
  if (!ura || !cardReadyForSave())
    return;
  const uint32_t size = ura_state_size();
  uint8_t *blob = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
  if (!blob)
    return;
  ura_state_save(ura, blob);
  const int slot = cardSaveWrite(game.path, blob, size);
  if (slot >= 0) {
    ura->eeprom_dirty = 0;
    Serial.printf("[uratama] saved (ok)\n");
    cardSaveDone();
  } else {
    Serial.printf("[uratama] can't write the save: the one before it is kept\n");
    cardSaveFailed("the saved game");
  }
  free(blob);
}

static void uraStart() {
  ura = (Ura *)heap_caps_calloc(1, sizeof(Ura), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);  // touched on every instruction
  if (!ura || !romImage)
    fatalScreen("no memory for the game");
  // (the ROM stays in PSRAM: the game sleeps most of the time and needs only ~0.15 M instructions a second)
  memset(ura->eeprom, 0xFF, sizeof ura->eeprom);  // a new EEPROM is blank
  ura_init(ura, romImage, romBytes);
  const bool resumed = loadSave();
  ura_ir = toyLinkAttach(LINK_FAMILY_URATAMA);
  soundStartUs = esp_timer_get_time() - 1000000;
  Lcd *lcd = &E->lcd;  // the panel code looks at these
  lcd->sleep_out = true;
  lcd->disp_on = true;
  lcd->inverted = false;
  lcd->madctl = 0;
  E->stay_awake = true;
  Serial.printf("[uratama] core ready (%s), pc %04x\n", resumed ? "saved game" : "new game", (unsigned)ura->pc);
}

static inline double uraSeconds() {
  return toyOffset + (double)ura->cycles / URA_CLOCK_HZ;
}

// The tone generator is looked at after every millisecond of toy time: a change of pitch or silence becomes a note event, stamped in toy time.
static uint32_t uraToneHz = 0;
static void uraRun(uint32_t cycles) {
  while (cycles) {
    const uint32_t step = cycles < 1000 ? cycles : 1000;
    ura_run(ura, step);
    cycles -= step;
    const uint32_t hz = ura_tone_hz(ura);
    if (hz != uraToneHz) {
      if (hz >= 60 && hz <= 12000)
        pushTone(uraSeconds(), (float)hz, 1);
      else if (uraToneHz)
        pushTone(uraSeconds(), (float)uraToneHz, 0);
      uraToneHz = (hz >= 60 && hz <= 12000) ? hz : 0;
    }
    if (ura->crashed)
      break;
  }
}

static void uraLoop() {
  static uint64_t lastUs = 0, lastKeyPollUs = 0, lastRenderUs = 0, behindUs = 0;
  static uint32_t keyHeldUntil[3] = {0, 0, 0};
  static uint8_t keysDown = 0;
  static uint32_t lastSaveMs = 0;

  const uint64_t now = esp_timer_get_time();
  if (resyncWanted || !lastUs) {
    if (lastUs)
      flushTones(uraSeconds(), true);
    lastUs = now;
    behindUs = 0;
    resyncWanted = false;
    toyOffset = wallSeconds() - (double)ura->cycles / URA_CLOCK_HZ;
  }
  uint64_t due = now - lastUs + behindUs;
  if (due > CATCH_UP_MAX_US) {
    statLostUs += due - CATCH_UP_MAX_US;
    toyOffset += (due - CATCH_UP_MAX_US) / 1e6;
    due = CATCH_UP_MAX_US;
  }
  behindUs = due > RUN_MAX_US ? due - RUN_MAX_US : 0;
  if (due > RUN_MAX_US)
    due = RUN_MAX_US;
  lastUs = now;

  const uint32_t ms = millis();
  const bool dark = displayMonoScreenTick();
  const uint8_t tapped = buttonsForGame();
  uint8_t held = 0;  // a tap is held at least KEY_HOLD_MS (as tamagoLoop)
  for (int i = 0; i < 3; i++) {
    if ((tapped & (1 << i)) && !(keysDown & (1 << i)) && (int32_t)(keyHeldUntil[i] - ms) <= 0)
      keyHeldUntil[i] = ms + KEY_HOLD_MS;
    if ((tapped & (1 << i)) || (int32_t)(keyHeldUntil[i] - ms) > 0)
      held |= (uint8_t)(1 << i);
  }
  keysDown = held;
  if (keysWaitRelease) {
    keysWaitRelease = held != 0;
    held = 0;
  }
  ura_set_keys(ura, held);
  const uint64_t cyclesBefore = ura->cycles, instrBefore = ura->instr, runStartUs = esp_timer_get_time();
  toyOffset += runWithLink(due, [](uint32_t us) { uraRun(us * (URA_CLOCK_HZ / 1000000u)); }, [] { return ura->cycles * 4; }) / 1e6;
  flushTones(uraSeconds(), false);
  const bool keptUp = esp_timer_get_time() - runStartUs <= due + LATE_OK_US && !behindUs;  // (see the Tama-Go loop)
  E->emu_secs = uraSeconds() - SOUND_LOOKAHEAD;
  speedStats(runStartUs, (ura->cycles - cyclesBefore) * (TG_CLOCK_HZ / URA_CLOCK_HZ), ura->instr - instrBefore);

  if (now - lastKeyPollUs > 12000) {
    batteryMeterTick();
    lastKeyPollUs = now;
    uint8_t pressed;
    buttonsPoll(&pressed);
  }
  if (menuCheckHold())
    resyncWanted = true;
  if (now - lastRenderUs > 33000) {
    lastRenderUs = now;
    const uint64_t renderStartUs = esp_timer_get_time();
    renderLcd(false);
    statRenderUs += esp_timer_get_time() - renderStartUs;
  }
  if (ura->crashed) {
    static bool told = false;
    if (!told) {
      told = true;
      Serial.printf("[uratama] unknown opcode %02x at %04x: the toy stopped\n", ura->crash_op, ura->crash_pc);
    }
  }
  if (ms - lastSaveMs > SAVE_EVERY_MS || cardSaveWaits()) {
    lastSaveMs = ms;
    uraSave();
  }
  powerMonoStep(dark, keptUp);
}
