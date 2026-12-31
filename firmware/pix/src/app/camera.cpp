#include "camera.h"

#include <Preferences.h>
#include <SD.h>
#include <ff.h>

#include "core.h"
#include "pixflash.h"

extern Preferences prefs;  // pix.ino

static void cameraShow();

constexpr const char *CAMERA_KEY = "pxcam";
constexpr const char *RANDOM_NAME = "*";  // what NVS holds for "random" (no file can have this name)
constexpr int MAX_FILES = 64, NAME_BYTES = 40;

// Flat colours: the five of the Pix colour chart, which are what the toy looks for in a picture (cooking makes an ingredient of the
// colour it finds, EXPLORE meets by it). With one chosen the camera sees nothing but that colour. NVS holds "#Red" and so on.
struct Colour {
  const char *name;
  uint8_t r, g, b;
};
static const Colour COLOURS[] = {{"Red", 237, 28, 36}, {"Yellow", 255, 242, 0}, {"Blue", 63, 72, 204}, {"White", 255, 255, 255}, {"Black", 0, 0, 0}};
constexpr int COLOUR_COUNT = sizeof COLOURS / sizeof COLOURS[0];
static int colourAt = -1;  // which of them is chosen, -1: a picture, random or none

static uint8_t *picture = nullptr;  // what pix_set_camera() points at: the core keeps the pointer, so it is filled only between frames
static bool pictureThere = false;   // it holds one: without, the camera sends nothing
static char current[NAME_BYTES] = "";
static bool coreStarted = false;  // pix_set_camera() needs the core's state, which exists only after pix_init()

// The pictures of the folder, by name: read once, and again after a file has come over USB.
static char (*names)[NAME_BYTES] = nullptr;
static int fileCount = 0;

// A picture is read by a task of its own into a second buffer, 0.1 s from most cards and over a second from some, which neither the menu
// nor the toy's frames wait for: the choice shows at once and the two buffers change places when the picture is there. "Random" is another
// picture of the folder after every use of the camera, so the toy's EXPLORE and photos do not always see the same thing; that one waits
// until the camera is off.
constexpr uint32_t IDLE_MS = 1500;  // no camera frame for this long: the camera is off (it sends at least 4 a second while on)
enum LoadState { LOAD_IDLE, LOAD_RUNNING, LOAD_READY, LOAD_FAILED };
static bool randomMode = false;
static uint8_t *spare = nullptr;
static volatile int loadState = LOAD_IDLE;
static char wanted[NAME_BYTES] = "", loading[NAME_BYTES] = "";  // the picture that is to come, "" for none; the one the task reads
static bool wantedAtOnce = false;                               // it was chosen: it does not wait until the camera is off
static uint64_t lastFrames = 0;
static uint32_t lastFrameMs = 0;
static bool usedSinceChange = false;

static bool isPicture(const FILINFO &f) {
  const size_t n = strlen(f.fname);
  return !(f.fattrib & AM_DIR) && f.fsize == CAMERA_BYTES && f.fname[0] != '.' && n > 4 && n < NAME_BYTES && !strcasecmp(f.fname + n - 4, ".yuv");
}

void cameraReadFolder() {
  fileCount = 0;
  FF_DIR folder;
  FILINFO *f = (FILINFO *)heap_caps_malloc(sizeof(FILINFO), MALLOC_CAP_SPIRAM);
  char path[32];
  snprintf(path, sizeof path, "0:%s", CAMERA_FOLDER);  // the only card
  pixFlashLock();
  if (names && f && f_opendir(&folder, path) == FR_OK) {
    while (fileCount < MAX_FILES && f_readdir(&folder, f) == FR_OK && f->fname[0]) {
      if (isPicture(*f))
        strlcpy(names[fileCount++], f->fname, NAME_BYTES);
    }
    f_closedir(&folder);
  }
  pixFlashUnlock();
  free(f);
  if (fileCount)
    qsort(names, fileCount, NAME_BYTES, [](const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); });
}

static bool readPicture(const char *name, uint8_t *into) {
  constexpr uint32_t PIECE = 4096;  // the toy wants the card as well: it gets it after every piece
  char path[64];
  snprintf(path, sizeof path, "%s/%s", CAMERA_FOLDER, name);
  pixFlashLock();
  File f = SD.open(path, "r");
  bool ok = (bool)f;
  for (uint32_t at = 0; ok && at < CAMERA_BYTES;) {
    const uint32_t n = min(CAMERA_BYTES - at, PIECE);
    ok = f.read(into + at, n) == n;
    at += n;
    pixFlashUnlock();
    vTaskDelay(1);
    pixFlashLock();
  }
  f.close();
  pixFlashUnlock();
  return ok;
}

static void want(const char *name, bool atOnce) {
  strlcpy(wanted, name, sizeof wanted);
  wantedAtOnce = atOnce;
}

// One of the folder's pictures, or none with "".
static void useFile(const char *name) {
  colourAt = -1;
  strlcpy(current, name, sizeof current);
  want(name, true);
  if (!*name) {
    pictureThere = false;
    cameraShow();
  }
  Serial.printf("[pix] camera: %s%s\n", *name ? name : "no picture (black)", randomMode ? " (random)" : "");
}

// A colour tapped on the screen: a frame of its own, shown to the camera until the camera goes off.
constexpr uint32_t DOTS_OFF_MS = 600;      // no camera frame for this long: the dots go (the camera sends 4 frames a second)
constexpr uint32_t SHUTTER_AFTER_MS = 900;  // from the tap to the shutter: the toy's photo is its screen, which must show the colour first
constexpr uint32_t SHUTTER_HOLD_MS = 200;
constexpr uint32_t SHUTTER_READY_MS = 500, SHUTTER_GIVE_UP_MS = 15000;  // tapped while a view starts or saves: from when it takes a photo again (a save takes 9 s)
static bool flatOn = false, cameraSeen = false;
static uint32_t shutterAtMs = 0, tappedMs = 0;  // 0: no shutter press is due; when the colour was tapped
static bool shutterWaited = false;                // it was tapped while the toy took no photo

// A flat colour is one line, which the camera sends over and over. Each has its own, made once: the camera reads the old one until its frame
// has ended (pix_set_camera).
constexpr uint32_t LINE_BYTES = 320 * 2 * 4;  // (the code readers ask for longer lines)
static uint8_t *colourLines = nullptr;        // PSRAM, LINE_BYTES for each of COLOURS
static void showColour(int which) {
  if (coreStarted && colourLines)
    pix_set_camera_line(colourLines + which * LINE_BYTES, LINE_BYTES);
}

// What the menu row chose, as far as the core exists.
static void cameraShow() {
  flatOn = false;
  if (colourAt >= 0)
    showColour(colourAt);
  else if (coreStarted)
    pix_set_camera(pictureThere ? picture : nullptr);
}

void cameraApply() {
  coreStarted = true;  // first called by pix.ino right after pix_init()
  cameraShow();
}

// A line of one colour, converted as tools/pix/camera_picture.py converts a picture.
static void fillColour(uint8_t *into, const Colour &c) {
  const int y = (77 * c.r + 150 * c.g + 29 * c.b + 128) >> 8;
  const int cb = constrain((128 * 256 + 144 * (c.b - y) + 128) >> 8, 0, 255), cr = constrain((128 * 256 + 183 * (c.r - y) + 128) >> 8, 0, 255);
  for (uint32_t i = 0; i < LINE_BYTES; i += 4) {
    into[i] = into[i + 2] = (uint8_t)y;
    into[i + 1] = (uint8_t)cb;
    into[i + 3] = (uint8_t)cr;
  }
}

// The camera sees one colour (the menu row's choice).
static void useColour(int which) {
  const Colour &c = COLOURS[which];
  want("", true);
  randomMode = false;
  colourAt = which;
  strlcpy(current, c.name, sizeof current);
  cameraShow();
  Serial.printf("[pix] camera: %s (a flat colour)\n", c.name);
}

static void useRandom() {
  randomMode = true;
  useFile(fileCount ? names[esp_random() % fileCount] : "");
}

static void remember() {
  char value[NAME_BYTES + 1];
  snprintf(value, sizeof value, "%s%s", colourAt >= 0 ? "#" : "", randomMode ? RANDOM_NAME : current);
  prefs.putString(CAMERA_KEY, value);
}

static int indexOf(const char *name) {
  for (int i = 0; i < fileCount; i++) {
    if (!strcasecmp(name, names[i]))
      return i;
  }
  return -1;
}

bool cameraBegin() {
  picture = (uint8_t *)heap_caps_malloc(CAMERA_BYTES, MALLOC_CAP_SPIRAM);
  names = (char(*)[NAME_BYTES])heap_caps_malloc(MAX_FILES * NAME_BYTES, MALLOC_CAP_SPIRAM);
  colourLines = (uint8_t *)heap_caps_malloc(COLOUR_COUNT * LINE_BYTES, MALLOC_CAP_SPIRAM);
  if (!picture || !names || !colourLines)
    return false;
  for (int i = 0; i < COLOUR_COUNT; i++)
    fillColour(colourLines + i * LINE_BYTES, COLOURS[i]);
  cameraReadFolder();
  const String saved = prefs.getString(CAMERA_KEY, "");
  for (int i = 0; i < COLOUR_COUNT; i++) {
    if (saved.length() > 1 && saved[0] == '#' && saved.substring(1).equalsIgnoreCase(COLOURS[i].name)) {
      useColour(i);
      return true;
    }
  }
  const int at = indexOf(saved.c_str());
  if (saved == RANDOM_NAME)
    useRandom();
  else if (saved.length() == 0 && prefs.isKey(CAMERA_KEY))  // "none" was chosen
    useFile("");
  else  // the one chosen last, or the first
    useFile(at >= 0 ? names[at] : fileCount ? names[0] : "");
  return true;
}

void cameraNext() {  // ... the files, random, the five colours, none ...
  const int at = indexOf(current);
  const bool file = colourAt < 0 && !randomMode && at >= 0, none = colourAt < 0 && !randomMode && !*current;
  if (colourAt >= 0 && colourAt + 1 < COLOUR_COUNT) {
    useColour(colourAt + 1);
  } else if (colourAt >= 0) {
    useFile("");
  } else if ((file || none) && at + 1 < fileCount) {
    useFile(names[at + 1]);
  } else if (file && fileCount >= 2) {
    useRandom();
  } else {
    useColour(0);
  }
  remember();
}

void cameraChooseRandom() {
  useRandom();
  remember();
}

static void loadMain(void *) {
  loadState = readPicture(loading, spare) ? LOAD_READY : LOAD_FAILED;
  vTaskDelete(nullptr);
}

// The picture that is wanted, step by step: read, then shown.
static void loadPoll(bool idle) {
  const bool still = !strcmp(loading, wanted);  // the menu may have chosen something else meanwhile
  if (loadState == LOAD_READY && still && (wantedAtOnce || idle)) {
    uint8_t *const t = picture;
    picture = spare;
    spare = t;
    pictureThere = true;
    strlcpy(current, loading, sizeof current);
    want("", true);
    if (!flatOn)  // (a tapped colour has the camera until it goes off)
      cameraShow();
    usedSinceChange = false;
    loadState = LOAD_IDLE;
    Serial.printf("[pix] camera: %s is there\n", current);
  } else if (loadState == LOAD_FAILED && still) {
    Serial.printf("[pix] camera: %s can't be read\n", loading);
    if (wantedAtOnce)
      useFile("");
    want("", true);
    usedSinceChange = false;  // the same picture stays until the camera was used again
    loadState = LOAD_IDLE;
  } else if ((loadState == LOAD_READY || loadState == LOAD_FAILED) && !still) {
    loadState = LOAD_IDLE;
  } else if (loadState == LOAD_IDLE && *wanted) {
    if (!spare)
      spare = (uint8_t *)heap_caps_malloc(CAMERA_BYTES, MALLOC_CAP_SPIRAM);
    strlcpy(loading, wanted, sizeof loading);
    loadState = LOAD_RUNNING;
    if (!spare || xTaskCreatePinnedToCore(loadMain, "pixcam", 4096, nullptr, 1, nullptr, 0) != pdPASS)
      loadState = LOAD_FAILED;
  }
}

bool cameraLoading() {
  return *wanted || loadState != LOAD_IDLE;
}

bool cameraOn() {
  return cameraSeen && millis() - lastFrameMs < DOTS_OFF_MS;
}

bool cameraShutterHeld() {
  return shutterAtMs && (int32_t)(millis() - shutterAtMs) >= 0;
}

void cameraTapColour(int which) {
  if (which < 0 || which >= COLOUR_COUNT || !coreStarted || !cameraOn())
    return;
  showColour(which);
  flatOn = true;
  shutterAtMs = millis() + SHUTTER_AFTER_MS;
  if (!shutterAtMs)
    shutterAtMs = 1;
  tappedMs = millis();
  shutterWaited = false;
  Serial.printf("[pix] camera: %s tapped on the screen; the shutter follows\n", COLOURS[which].name);
}

void cameraPoll() {
  if (!coreStarted || !picture)
    return;
  const uint64_t frames = pix_stat(PIX_STAT_CAMERA_FRAMES);
  const uint32_t now = millis();
  if (frames != lastFrames) {
    if (frames > lastFrames) {  // not the count starting again at a power-up of the toy
      lastFrameMs = now;
      usedSinceChange = true;
      cameraSeen = true;
    }
    lastFrames = frames;
  }
  const bool idle = now - lastFrameMs >= IDLE_MS;
  if (shutterAtMs && (int32_t)(now - shutterAtMs) < 0) {  // still to come: the toy may take no photo now
    const int photo = pix_photo();
    if (photo == PIX_PHOTO_BUSY && now - tappedMs < SHUTTER_GIVE_UP_MS) {
      shutterWaited = true;
      if ((int32_t)(shutterAtMs - now) < (int32_t)SHUTTER_READY_MS)
        shutterAtMs = (now + SHUTTER_READY_MS) | 1;
    } else if (shutterWaited && (photo == PIX_PHOTO_NO || photo == PIX_PHOTO_ICON)) {
      shutterAtMs = 0;  // the view was left meanwhile: no photo of the room
    }
  }
  if (shutterAtMs && (int32_t)(now - shutterAtMs) >= (int32_t)SHUTTER_HOLD_MS)
    shutterAtMs = 0;
  if (flatOn && idle && !shutterAtMs)
    cameraShow();  // the camera is off: the next use sees the menu row's choice again
  if (randomMode && !*wanted && usedSinceChange && idle) {  // another picture for the next time, any but the one in use
    const int now = indexOf(current), others = fileCount - (now >= 0);
    const int pick = others > 0 ? (int)(esp_random() % (uint32_t)others) : -1;
    usedSinceChange = false;
    if (pick >= 0)
      want(names[now >= 0 && pick >= now ? pick + 1 : pick], false);
  }
  loadPoll(idle);
}

const char *cameraName() {
  return current;
}

bool cameraRandom() {
  return randomMode;
}

int cameraCount() {
  return fileCount;
}
