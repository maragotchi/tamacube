#include "board_frame.h"

#include <Preferences.h>
#include <SD.h>
#include <dirent.h>
#include <esp_heap_caps.h>

constexpr int PANEL = 480, F = BOARD_FRAME_W, SIDE = BOARD_FRAME_PICTURE;
static_assert(F + SIDE + F == PANEL, "the frame's geometry is the border file's");

// The settings are the Tamagotchi app's, in the "tama" namespace every app shares.
static Preferences &settings() {
  static Preferences nvs;
  static bool ready = false;
  if (!ready)
    ready = nvs.begin("tama", false);
  return nvs;
}

static uint16_t swapped(uint16_t c) {
  return (uint16_t)(c << 8 | c >> 8);
}

// ---- the border --------------------------------------------------------------------------------------------------------------------------
constexpr uint8_t LEVELS[] = {20, 40, 60, 80, 100};
constexpr int LEVEL_COUNT = sizeof LEVELS, LEVEL_DEFAULT = 3;
constexpr uint8_t FROM_CARD = 200;   // the Tamagotchi app's mark for "a border from the card" in its "bez" setting (0: none)
constexpr int CORNER_RADIUS = 40;    // the panel's own rounded corners stay black
constexpr size_t TOP_PIXELS = (size_t)PANEL * F, SIDE_PIXELS = (size_t)F * SIDE, STRIP_PIXELS = 2 * TOP_PIXELS + 2 * SIDE_PIXELS;
constexpr size_t BORDER_HEAD = 8;

static char appName[8] = "";
static char borderName[BOARD_BORDER_NAME] = "";
static uint8_t level = LEVEL_DEFAULT;
static bool shared = false;
static uint16_t *strips = nullptr;  // the border as in its file: top, bottom, left, right
static uint16_t *lit = nullptr;     // ... at the brightness chosen, black outside the rounded corners, high byte first: as the panel takes it

// The setting `base` for every game, or this app's own ("bez" -> "bezsmart").
static const char *key(const char *base) {
  static char name[16];
  snprintf(name, sizeof name, "%s%s", base, shared ? "" : appName);
  return name;
}

static int outside(int v) {
  return v < CORNER_RADIUS ? CORNER_RADIUS - v : v > PANEL - 1 - CORNER_RADIUS ? v - (PANEL - 1 - CORNER_RADIUS) : 0;
}
static bool outsideCorners(int x, int y) {
  const int cx = outside(x), cy = outside(y);
  return cx * cx + cy * cy > CORNER_RADIUS * CORNER_RADIUS;
}

static uint16_t dimmed(uint16_t c) {
  const int percent = LEVELS[level];
  return (uint16_t)((c >> 11) * percent / 100 << 11 | (c >> 5 & 63) * percent / 100 << 5 | (c & 31) * percent / 100);
}

static void light() {
  if (!borderName[0] || !strips)
    return;
  if (!lit)
    lit = (uint16_t *)heap_caps_malloc(STRIP_PIXELS * 2, MALLOC_CAP_SPIRAM);
  if (!lit)
    return;
  for (size_t i = 0; i < STRIP_PIXELS; i++) {
    const bool wide = i < 2 * TOP_PIXELS;  // the top and bottom strips: only they reach into the corners
    const int x = (int)(i % PANEL), y = (int)(i / PANEL);
    lit[i] = wide && outsideCorners(x, y < F ? y : y + SIDE) ? 0 : swapped(dimmed(strips[i]));
  }
}

// Opens a border's file with its header read. A File that is false: not there, or not a border.
static File openBorder(const char *name) {
  char path[64];
  if (!name || !name[0] || strlen(name) >= BOARD_BORDER_NAME || strchr(name, '/'))
    return File();
  snprintf(path, sizeof path, "/borders/%s.bdr", name);
  File f = SD.open(path, FILE_READ);
  uint8_t head[BORDER_HEAD];
  if (f && f.size() == BORDER_HEAD + STRIP_PIXELS * 2 && f.read(head, sizeof head) == sizeof head && !memcmp(head, "TBDR", 4) &&
      (head[4] | head[5] << 8) == PANEL && (head[6] | head[7] << 8) == F)
    return f;
  Serial.printf("[border] %s: not a border this board can read\n", path);
  return File();
}

static bool load(const char *name) {
  File f = openBorder(name);
  if (!f)
    return false;
  uint16_t *read = (uint16_t *)heap_caps_malloc(STRIP_PIXELS * 2, MALLOC_CAP_SPIRAM);
  const bool ok = read && f.read((uint8_t *)read, STRIP_PIXELS * 2) == STRIP_PIXELS * 2;
  f.close();
  if (!ok) {
    Serial.printf("[border] %s: %s\n", name, read ? "the card stopped answering" : "no memory for it");
    free(read);
    return false;
  }
  free(strips);
  strips = read;
  strlcpy(borderName, name, sizeof borderName);
  light();
  return lit != nullptr;
}

static void loadSettings() {
  Preferences &nvs = settings();
  shared = nvs.getUChar("bzall", 0) != 0;
  level = nvs.getUChar(key("bzl"), LEVEL_DEFAULT);
  if (level >= LEVEL_COUNT)
    level = LEVEL_DEFAULT;
  borderName[0] = 0;
  if (nvs.getUChar(key("bez"), 0) == FROM_CARD) {
    const String name = nvs.getString(key("bzf"), "");
    if (!load(name.c_str()))
      borderName[0] = 0;  // (taken off the card since: none, and the setting stays for when it is back)
  }
}

void boardFrameBegin(const char *app) {
  strlcpy(appName, app, sizeof appName);
  loadSettings();
}

const char *boardBorderName() {
  return borderName;
}

static void save() {
  Preferences &nvs = settings();
  nvs.putUChar(key("bez"), borderName[0] ? FROM_CARD : 0);
  nvs.putString(key("bzf"), borderName);
  nvs.putUChar(key("bzl"), level);
}

bool boardBorderUse(const char *name) {
  if (!name[0])
    borderName[0] = 0;
  else if (!load(name))
    return false;
  save();
  return true;
}

int boardBorderPercent() {
  return LEVELS[level];
}

void boardBorderNextPercent() {
  level = (uint8_t)((level + 1) % LEVEL_COUNT);
  light();
  save();
}

bool boardBorderShared() {
  return shared;
}

// What is on the screen stays: the border shown now becomes everyone's, or this app's own.
void boardBorderSetShared(bool now) {
  shared = now;
  settings().putUChar("bzall", now ? 1 : 0);
  save();
}

int boardBorderList(char (*names)[BOARD_BORDER_NAME], int max) {
  int n = 0;
  DIR *folder = opendir(BOARD_SD_MOUNT "/borders");  // by name: SD's openNextFile opens every file it lists
  for (const struct dirent *e = folder ? readdir(folder) : nullptr; e && n < max; e = readdir(folder)) {
    const size_t length = strlen(e->d_name);
    if (e->d_name[0] == '.' || length <= 4 || length - 4 >= BOARD_BORDER_NAME || strcasecmp(e->d_name + length - 4, ".bdr"))
      continue;
    char name[BOARD_BORDER_NAME];
    memcpy(name, e->d_name, length - 4);
    name[length - 4] = 0;
    int at = n++;
    for (; at > 0 && strcasecmp(names[at - 1], name) > 0; at--)  // sorted, so that the order is not the card's
      memcpy(names[at], names[at - 1], BOARD_BORDER_NAME);
    memcpy(names[at], name, BOARD_BORDER_NAME);
  }
  if (folder)
    closedir(folder);
  return n;
}

bool boardBorderPicture(const char *name, uint16_t *out) {
  constexpr int S = BOARD_BORDER_PICTURE;
  constexpr uint16_t GAME = 0x2104;
  for (int y = 0; y < S; y++) {
    for (int x = 0; x < S; x++) {
      const int px = x * PANEL / S, py = y * PANEL / S;
      out[y * S + x] = px >= F && px < F + SIDE && py >= F && py < F + SIDE ? GAME : 0;
    }
  }
  if (!name[0])
    return true;
  File f = openBorder(name);
  uint16_t *row = f ? (uint16_t *)malloc(PANEL * 2) : nullptr;
  bool ok = row != nullptr;
  size_t strip = BORDER_HEAD;  // where the strip being read starts in the file: top, bottom, left, right
  for (int s = 0; s < 4 && ok; s++) {
    const int x0 = s == 3 ? F + SIDE : 0, y0 = s == 0 ? 0 : s == 1 ? F + SIDE : F, w = s < 2 ? PANEL : F, h = s < 2 ? F : SIDE;
    for (int y = 0; y < S && ok; y++) {
      const int py = y * PANEL / S;
      if (py < y0 || py >= y0 + h)
        continue;
      ok = f.seek(strip + (size_t)(py - y0) * w * 2) && f.read((uint8_t *)row, w * 2) == (size_t)w * 2;
      for (int x = 0; x < S && ok; x++) {
        const int px = x * PANEL / S;
        if (px >= x0 && px < x0 + w && !outsideCorners(px, py))
          out[y * S + x] = dimmed(row[px - x0]);
      }
    }
    strip += (size_t)w * h * 2;
  }
  if (f)
    f.close();
  free(row);
  return ok;
}

void boardFrameRow(uint16_t *out, int x0, int y, int w, int darker, int white) {
  if (borderName[0] && lit) {
    const uint16_t *from = y < F           ? lit + (size_t)y * PANEL + x0
                           : y >= F + SIDE ? lit + TOP_PIXELS + (size_t)(y - F - SIDE) * PANEL + x0
                           : x0 < F        ? lit + 2 * TOP_PIXELS + (size_t)(y - F) * F + x0
                                           : lit + 2 * TOP_PIXELS + SIDE_PIXELS + (size_t)(y - F) * F + (x0 - F - SIDE);
    memcpy(out, from, (size_t)w * 2);
  } else {
    memset(out, 0, (size_t)w * 2);
  }
  if (!darker && !white)
    return;
  for (int x = 0; x < w; x++) {
    const uint16_t c = swapped(out[x]);
    int r = c >> 11, g = c >> 5 & 63, b = c & 31;
    r = r * (16 - darker) >> 4;
    g = g * (16 - darker) >> 4;
    b = b * (16 - darker) >> 4;
    r += (31 - r) * white / 255;
    g += (63 - g) * white / 255;
    b += (31 - b) * white / 255;
    out[x] = swapped((uint16_t)(r << 11 | g << 5 | b));
  }
}

struct FlashStep {
  uint16_t atMs, white;
};
static const FlashStep FLASH[] = {{0, 255}, {140, 190}, {220, 120}, {300, 55}};
constexpr uint32_t FLASH_END_MS = 380;
static volatile uint32_t flashFrom = 0;

void boardFlashStart() {
  flashFrom = millis() | 1;
}

int boardFlashWhite() {
  const uint32_t from = flashFrom;
  if (!from)
    return -1;
  const int32_t ms = (int32_t)(millis() - from);
  if (ms >= (int32_t)FLASH_END_MS) {
    flashFrom = 0;
    return -1;
  }
  int white = 255;
  for (const FlashStep &s : FLASH) {
    if (ms >= s.atMs)
      white = s.white;
  }
  return white;
}

// ---- the battery icon --------------------------------------------------------------------------------------------------------------------
enum Mode : uint8_t { ALWAYS, AUTO, OFF, MODES };
constexpr const char *MODE_KEY = "batt_icon";
constexpr int LOW_PERCENT = 20, WARN_PERCENT = 5;
constexpr uint32_t READ_EVERY_MS = 2000, WAKE_SHOWN_MS = 2000, WARN_BLINK_MS = 1000;
constexpr uint16_t WHITE = 0xFFFF, BLACK = 0x0000, CHARGING = 0x07FF, GOOD = 0x07E0, LOW_CHARGE = 0xFD20, EMPTY = 0xF800, BOLT_YELLOW = 0xFFE0;
// Where the digits and the bolt start, and how thick the black outline is. The 1.54's LCD shows half as many pixels, each the average of 2 x 2 of
// these: there everything stands on even places, or it comes out blurred (as in the Tamagotchi app's battery_meter.cpp).
#ifdef TAMA_BOARD_LCD154
constexpr int OUTLINE = 2, TEXT_SHIFT = 0, GLYPH_Y = 8, BOLT_X = 76;
#else
constexpr int OUTLINE = 1, TEXT_SHIFT = 1, GLYPH_Y = 9, BOLT_X = 77;
#endif
constexpr uint16_t NOTHING = 0x0821;  // a colour the icon never uses: what is behind shows there

static int mode = -1;  // not read from the settings yet
static BatteryStatus battery = {false, false, false, -1, 0, -1};
static uint16_t *icon = nullptr;     // BOARD_METER_W x BOARD_METER_H, as `iconKey` says
static uint32_t iconKey = 0, looks = 0;

static Mode iconMode() {
  if (mode < 0) {
    mode = settings().getUChar(MODE_KEY, AUTO);
    if (mode >= MODES)
      mode = AUTO;
  }
  return (Mode)mode;
}

const char *boardMeterModeName() {
  const Mode m = iconMode();
  return m == ALWAYS ? "Always on" : m == AUTO ? "Auto hide" : "Off";
}

bool boardMeterAlwaysOn() {
  return iconMode() == ALWAYS;
}

void boardMeterNextMode() {
  mode = (iconMode() + 1) % MODES;
  settings().putUChar(MODE_KEY, (uint8_t)mode);
}

BatteryStatus boardMeterBattery() {
  return battery;
}

static const uint8_t GLYPHS[12][7] = {
    // 0-9, then '%' and '-'
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}, {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13}, {0x00, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x00}};
static const uint8_t BOLT[7] = {0x06, 0x0C, 0x18, 0x3E, 0x0C, 0x18, 0x30};

static void rect(int x0, int y0, int x1, int y1, uint16_t colour) {
  for (int y = max(y0, 0); y < min(y1, BOARD_METER_H); y++) {
    for (int x = max(x0, 0); x < min(x1, BOARD_METER_W); x++)
      icon[y * BOARD_METER_W + x] = colour;
  }
}

// One 2 x 2 dot per set bit of a glyph row. Pass 0 draws each dot's black outline, pass 1 the dot itself on top.
static void bits(const uint8_t *rows, int width, int x0, int y0, uint16_t colour, int pass) {
  for (int r = 0; r < 7; r++) {
    for (int c = 0; c < width; c++) {
      if (!(rows[r] & 1 << (width - 1 - c)))
        continue;
      const int x = x0 + c * 2, y = y0 + r * 2;
      if (pass == 0)
        rect(x - OUTLINE, y - OUTLINE, x + 2 + OUTLINE, y + 2 + OUTLINE, BLACK);
      else
        rect(x, y, x + 2, y + 2, colour);
    }
  }
}

// The per cent in white digits, then a battery body with a dark cell filled as far as it is charged. A warning's body is red: at 5 % the
// level is too thin a line to be seen.
static void draw(const BatteryStatus &b, bool warning) {
  for (int i = 0; i < BOARD_METER_W * BOARD_METER_H; i++)
    icon[i] = NOTHING;
  const bool known = b.present && b.percent >= 0;
  char text[8];
  if (known)
    snprintf(text, sizeof text, "%d%%", b.percent);
  else
    strcpy(text, "--%");
  const int n = strlen(text), x0 = 58 - n * 12 + TEXT_SHIFT;
  for (int pass = 0; pass < 2; pass++) {
    for (int k = 0; k < n; k++)
      bits(GLYPHS[text[k] == '%' ? 10 : text[k] == '-' ? 11 : text[k] - '0'], 5, x0 + k * 12, GLYPH_Y, WHITE, pass);
  }
  const uint16_t body = warning ? EMPTY : WHITE;
  rect(62 - OUTLINE, 6 - OUTLINE, 102 + OUTLINE, 26 + OUTLINE, BLACK);  // outline round the body and the nub
  rect(102 + OUTLINE, 12 - OUTLINE, 108 + OUTLINE, 20 + OUTLINE, BLACK);
  rect(62, 6, 102, 26, body);
  rect(102, 12, 108, 20, body);
  rect(66 - OUTLINE, 10 - OUTLINE, 98 + OUTLINE, 22 + OUTLINE, BLACK);  // the dark cell
  int width = known ? 32 * b.percent / 100 : 0;
  if (known && b.percent > 0 && width < 2)
    width = 2;
  if (OUTLINE == 2)
    width &= ~1;  // (the 1.54: whole pixels of its LCD)
  rect(66, 10, 66 + width, 22, b.charging ? CHARGING : b.percent >= 40 ? GOOD : b.percent >= LOW_PERCENT ? LOW_CHARGE : EMPTY);
  if (known && b.charging) {
    for (int pass = 0; pass < 2; pass++)
      bits(BOLT, 7, BOLT_X, GLYPH_Y, BOLT_YELLOW, pass);
  }
}

void boardMeterStep(bool lit, const BatteryStatus *known) {
  static uint32_t readMs = 0, litSince = 0, warnSince = 0;
  static bool wasLit = false;
  const uint32_t ms = millis();
  if (!lit) {
    wasLit = false;
    return;
  }
  if (known) {
    battery = *known;
  } else if (!wasLit || !readMs || ms - readMs >= READ_EVERY_MS) {
    battery = pmuReadBattery();
    readMs = ms ? ms : 1;
  }
  if (!wasLit)
    litSince = ms;
  wasLit = true;
  const bool measured = battery.present && battery.percent >= 0;
  const bool warning = iconMode() == OFF && measured && battery.percent <= WARN_PERCENT && !battery.charging && !battery.vbus;
  if (!warning)
    warnSince = ms;
  const bool shown = warning                 ? (ms - warnSince) / WARN_BLINK_MS % 2 == 0
                     : iconMode() == ALWAYS ? true
                     : iconMode() == AUTO   ? measured && (ms - litSince < WAKE_SHOWN_MS || battery.charging || battery.percent < LOW_PERCENT)
                                             : false;
  const uint32_t now = 1 | (battery.present ? 2 : 0) | (battery.charging ? 4 : 0) | (warning ? 8 : 0) | (uint32_t)(uint8_t)battery.percent << 8;
  if (now != iconKey) {
    if (!icon)
      icon = (uint16_t *)heap_caps_malloc((size_t)BOARD_METER_W * BOARD_METER_H * 2, MALLOC_CAP_SPIRAM);
    if (!icon)
      return;
    draw(battery, warning);
    iconKey = now;
  }
  looks = shown ? now : 0;
}

uint32_t boardMeterLooks(bool always) {
  return always ? iconKey : looks;
}

void boardMeterOver(uint16_t *row, int x0, int y, int w, bool always) {
  if (!iconKey || (!looks && !always) || y < BOARD_METER_Y || y >= BOARD_METER_Y + BOARD_METER_H)
    return;
  const uint16_t *from = icon + (y - BOARD_METER_Y) * BOARD_METER_W;
  for (int x = max(x0, BOARD_METER_X); x < min(x0 + w, BOARD_METER_X + BOARD_METER_W); x++) {
    if (from[x - BOARD_METER_X] != NOTHING)
      row[x - x0] = swapped(from[x - BOARD_METER_X]);
  }
}
bool boardMeterOverColumn(uint16_t *column, int x, bool always) {
  if (!iconKey || (!looks && !always) || x < BOARD_METER_X || x >= BOARD_METER_X + BOARD_METER_W)
    return false;
  const uint16_t *from = icon + (x - BOARD_METER_X);
  for (int y = BOARD_METER_Y; y < BOARD_METER_Y + BOARD_METER_H; y++, from += BOARD_METER_W) {
    if (*from != NOTHING)
      column[y] = swapped(*from);
  }
  return true;
}
