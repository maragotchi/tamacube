#include "board_replay.h"

#include <Arduino.h>
#include <SD.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "replay_circle.h"
#include "replay_core.h"

static constexpr uint32_t GIF_MS = 10000;  // the owner, 29 December: ten seconds

static BoardReplayGame game = {};
static ReplayRing ring;
static ReplayCircle circle;
static uint16_t *memory = nullptr;  // the ring's two pictures and its records, in PSRAM: only while the mod is on
static uint32_t ringWords = 0;
static bool turnedPicture = false;

// Held by who records, by who starts a GIF and by who gives the memory up: a menu is opened, and a command typed, on the other core.
static SemaphoreHandle_t mutex = nullptr;
struct Lock {
  bool have;
  explicit Lock(TickType_t wait) : have(mutex && xSemaphoreTake(mutex, wait) == pdTRUE) {}
  ~Lock() {
    if (have)
      xSemaphoreGive(mutex);
  }
};

void boardReplayBegin(const BoardReplayGame &now) {
  if (!mutex)
    mutex = xSemaphoreCreateMutex();
  game = now;
}

// ---- recording ------------------------------------------------------------------------------------------------------------------------
// The time in the ring is that of the lit screen: it stands still while the screen is dark or a menu is open, so a GIF has no long stop where
// the game was not to be seen.
static volatile uint32_t litMs = 0;
static uint32_t lastCallMs = 0, lastTakenMs = 0;
static uint32_t bandsWaiting = REPLAY_ALL_BANDS;
static bool fresh = false;  // nothing recorded yet
static uint32_t costTimes = 0, costUs = 0, costMostUs = 0;  // since the last boardReplayPrint()

static void cost(int64_t from) {
  const uint32_t us = (uint32_t)(esp_timer_get_time() - from);
  costTimes++;
  costUs += us;
  costMostUs = max(costMostUs, us);
}

// Twenty pictures a second; ten or seven when a game that scrolls all the time fills the memory faster than it should: a calmer film, but a
// longer one.
static bool due() {
  const uint32_t ms = millis(), since = ms - lastCallMs;
  lastCallMs = ms;
  litMs = litMs + (since > 100 ? 100 : since);
  const bool full = ring.usedWords() > ringWords / 4 * 3;
  const uint32_t reaches = litMs - ring.baseMs, gap = !full || reaches > 14000 ? 50 : reaches > 11000 ? 100 : 150;
  return fresh || litMs - lastTakenMs >= gap;
}

bool boardReplayRecording() {
  return memory;
}

void boardReplayPicture(const uint16_t *first, int stride, bool turned, uint32_t bands) {
  if (!memory)
    return;
  bandsWaiting |= bands;
  const Lock lock(0);
  if (!lock.have || !memory || !due() || !bandsWaiting)
    return;
  constexpr int LINES = 4, SIDE = REPLAY_GAME_SIDE;
  static_assert(32 * LINES == SIDE, "a bit for each four lines");
  const int64_t t0 = esp_timer_get_time();
  const int changed = __builtin_popcount(bandsWaiting) * LINES;
  if (!ring.open(litMs, changed * SIDE, changed))
    return;  // the GIF has not taken enough out yet: the next one has it all
  for (int band = 0; band < 32; band++, first += LINES * stride) {
    if (!(bandsWaiting >> band & 1)) {
      ring.skip(LINES * SIDE);
      continue;
    }
    for (int k = 0; k < LINES; k++)
      ring.put(first + k * stride, SIDE);
  }
  ring.close();
  turnedPicture = turned;
  bandsWaiting = 0;
  lastTakenMs = litMs;
  fresh = false;
  cost(t0);
}

void boardReplayLcdPicture(const uint8_t *dots, int w, int h, const uint8_t *icons, int iconCount) {
  constexpr int LONGEST = 48;  // the dots of the widest of them
  if (!memory || w * h + iconCount != game.cells || w > LONGEST || iconCount > LONGEST)
    return;
  const Lock lock(0);
  if (!lock.have || !memory || !due())
    return;
  const int64_t t0 = esp_timer_get_time();
  if (!ring.open(litMs, game.cells, h + 1))
    return;
  uint16_t row[LONGEST];
  for (int y = 0; y < h; y++, dots += w) {
    for (int x = 0; x < w; x++)
      row[x] = dots[x] & 3;
    ring.put(row, w);
  }
  for (int i = 0; i < iconCount; i++)
    row[i] = icons[i] & 3;
  ring.put(row, iconCount);
  ring.close();
  lastTakenMs = litMs;
  fresh = false;
  cost(t0);
}

// ---- the GIF, on the other core ----------------------------------------------------------------------------------------------------------
// The task makes bytes into `gifPipe`; who may talk to the card takes them out and writes them.
static constexpr uint32_t PIPE_BYTES = 16384, WRITE_BYTES = 2048;
struct Pipe {
  uint8_t *bytes = nullptr;
  volatile uint32_t in = 0, out = 0;  // counted on for ever
  volatile bool stop = false, done = false, ok = false;

  uint32_t waiting() const { return in - out; }
  bool write(const uint8_t *data, int n) {
    while (n > 0) {
      while (waiting() == PIPE_BYTES && !stop)
        vTaskDelay(2);
      if (stop)
        return false;
      const uint32_t at = in % PIPE_BYTES;
      const uint32_t some = min((uint32_t)n, min(PIPE_BYTES - waiting(), PIPE_BYTES - at));
      memcpy(bytes + at, data, some);
      __sync_synchronize();
      in = in + some;
      data += some;
      n -= some;
    }
    return true;
  }
  // The lowest priority there is, and still a pause now and then: this core's idle task has to have its turn, or the watchdog barks.
  void rest() {
    static uint32_t workedSince = 0;
    const uint32_t us = micros();
    if (us - workedSince < 4000)
      return;
    vTaskDelay(1);
    workedSince = micros();
  }
};
static Pipe gifPipe;
static ReplayGifWork *work = nullptr;
static ReplayLcd *lcd = nullptr;
static uint32_t gifFromMs = 0, gifToMs = 0, savingSince = 0, nextWriteMs = 0, written = 0, longestStepUs = 0;
static volatile uint32_t stackLeft = 0;
static volatile int gifPictures = 0;
static volatile bool saving = false;
static volatile bool opened = false;
static File file;
static char path[64];

// The file, and its first piece of the card: looking for a free one goes through the card's whole table the first time since the start. For
// that long somebody else may have to wait for the card, so not at the lowest priority.
static void openHere() {
  vTaskPrioritySet(NULL, 1);
  const bool made = game.open(&file, path, sizeof path) > 0;
  if (made) {
    file.write((uint8_t)0);
    file.flush();
    file.seek(0);
  }
  vTaskPrioritySet(NULL, tskIDLE_PRIORITY);
  __sync_synchronize();
  if (made)
    opened = true;
  else
    gifPipe.stop = true;
}

static void gifTask(void *) {
  if (game.openAside)
    openHere();
  if (!gifPipe.stop) {
    ReplayGif<Pipe> gif(gifPipe, *work);
    if (game.look)
      gifPipe.ok = gif.lcdGame(ring, gifFromMs, gifToMs, *lcd);
    else
      gifPipe.ok = gif.colourGame(ring, gifFromMs, gifToMs, turnedPicture, [](uint16_t c) { return game.colour ? game.colour(c) : c; });
    gifPictures = gif.framesMade;
  }
  stackLeft = uxTaskGetStackHighWaterMark(NULL);
  ring.locked = false;
  __sync_synchronize();
  gifPipe.done = true;
  vTaskDelete(NULL);
}

static void freeWork() {
  free(work);
  free(lcd);
  free(gifPipe.bytes);
  work = nullptr;
  lcd = nullptr;
  gifPipe.bytes = nullptr;
}

static void save(uint32_t toMs) {
  if (saving || !memory)
    return;
  const Lock lock(pdMS_TO_TICKS(50));
  if (!lock.have || !memory)
    return;
  if (fresh) {
    Serial.println("[replay] nothing recorded yet");
    return;
  }
  work = (ReplayGifWork *)heap_caps_malloc(sizeof *work, MALLOC_CAP_SPIRAM);
  lcd = (ReplayLcd *)heap_caps_calloc(1, sizeof *lcd, MALLOC_CAP_SPIRAM);
  gifPipe.bytes = (uint8_t *)heap_caps_malloc(PIPE_BYTES, MALLOC_CAP_SPIRAM);
  bool room = work && lcd && gifPipe.bytes;
  if (room) {
    if (game.look)
      game.look(*lcd);
    gifPipe.in = gifPipe.out = 0;
    gifPipe.stop = gifPipe.done = gifPipe.ok = false;
    gifToMs = toMs;
    gifFromMs = toMs > GIF_MS ? toMs - GIF_MS : 0;
    written = longestStepUs = 0;
    opened = false;
    savingSince = nextWriteMs = millis();
    ring.locked = true;
    constexpr BaseType_t OTHER_CORE = 0;  // the games are on core 1
    room = xTaskCreatePinnedToCore(gifTask, "replay", game.openAside ? 6144 : 4096, NULL, tskIDLE_PRIORITY, NULL, OTHER_CORE) == pdPASS;
  }
  if (!room) {
    ring.locked = false;
    freeWork();
    Serial.println("[replay] NOT saved: no memory");
    return;
  }
  game.flash();  // the circle was seen: as a screenshot's flash
  __sync_synchronize();
  saving = true;
}

bool boardReplaySaving() {
  return saving;
}

void boardReplayWriteStep() {
  if (!saving || (int32_t)(millis() - nextWriteMs) < 0)
    return;
  const int64_t t0 = esp_timer_get_time();
  const auto worked = [t0] { longestStepUs = max(longestStepUs, (uint32_t)(esp_timer_get_time() - t0)); };
  if (!opened && !gifPipe.stop) {
    if (game.openAside)
      return;  // the GIF's task is at it
    const int got = game.open(&file, path, sizeof path);
    if (got < 0)
      gifPipe.stop = true;
    opened = got > 0;
    worked();
    nextWriteMs = millis() + BOARD_REPLAY_REST_MS;
    return;
  }
  const bool done = gifPipe.done;  // before the look at what waits: nothing comes after it
  __sync_synchronize();
  const uint32_t waits = gifPipe.waiting();
  if (waits && !gifPipe.stop) {
    if (waits < WRITE_BYTES && !done)
      return;
    const uint32_t at = gifPipe.out % PIPE_BYTES, n = min(WRITE_BYTES, min(waits, PIPE_BYTES - at));
    if (file.write(gifPipe.bytes + at, n) != n)
      gifPipe.stop = true;
    worked();
    gifPipe.out = gifPipe.out + n;
    written += n;
    nextWriteMs = millis() + BOARD_REPLAY_REST_MS;
    return;
  }
  if (!done)
    return;
  if (file)
    file.close();
  worked();
  if (gifPipe.ok && !gifPipe.stop) {
    game.flash();  // it is on the card
    Serial.printf("[replay] saved %s (%d pictures, %u bytes, in %lu ms, longest step %.1f ms)\n", path, gifPictures, (unsigned)written,
                  (unsigned long)(millis() - savingSince), longestStepUs / 1000.0f);  // (the web app's screenshots page reads it)
  } else {
    if (opened)
      SD.remove(path);  // a piece of a GIF
    Serial.println("[replay] NOT saved: the card can't be written");
  }
  freeWork();
  __sync_synchronize();
  saving = false;
}

// ---- its memory --------------------------------------------------------------------------------------------------------------------------
static void takeMemory() {
  const size_t pictures = ((size_t)game.cells * 2 + ReplayRing::MORE) * 2, spare = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  const size_t piece = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  size_t bytes = game.most;
  if (spare < game.leaveFree + pictures + bytes)
    bytes = spare > game.leaveFree + pictures ? spare - game.leaveFree - pictures : 0;
  bytes = min(bytes, piece > pictures ? piece - pictures : 0) & ~(size_t)3;
  uint16_t *const got = bytes >= game.least ? (uint16_t *)heap_caps_malloc(pictures + bytes, MALLOC_CAP_SPIRAM) : nullptr;
  if (!got) {
    static bool told = false;
    if (!told)
      Serial.printf("[replay] no memory to record in (%u free)\n", (unsigned)spare);
    told = true;
    return;
  }
  ringWords = bytes / 2;
  ring.begin(got, ringWords, game.cells);
  bandsWaiting = REPLAY_ALL_BANDS;
  litMs = lastTakenMs = 0;
  fresh = true;
  memory = got;
  Serial.printf("[replay] recording, in %u KB\n", (unsigned)((pictures + bytes) / 1024));
}

void boardReplayStop() {
  if (!memory || saving)
    return;
  const Lock lock(portMAX_DELAY);
  if (!memory || saving)
    return;
  ring.end();
  free(memory);
  memory = nullptr;
}

void boardReplayMakeRoom(size_t wants) {
  if (!memory || saving || heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >= wants)
    return;
  boardReplayStop();
  Serial.println("[replay] the menu has its memory: recording starts again after it");
}

void boardReplayStep(bool on, bool seen) {
  constexpr uint32_t TRY_AGAIN_MS = 5000;
  static uint32_t triedMs = 0;
  if (!on)
    boardReplayStop();
  if (!on || !seen || memory || saving || !game.cells || (triedMs && millis() - triedMs < TRY_AGAIN_MS))
    return;
  const Lock lock(0);
  if (!lock.have)
    return;
  triedMs = millis() | 1;
  takeMemory();
}

// ---- the finger ----------------------------------------------------------------------------------------------------------------------------
static bool fingerDown = false;
static uint32_t fingerMs = 0, downLitMs = 0;

bool boardReplayFinger(bool there, int x, int y, uint32_t ms) {
  constexpr uint32_t LIFTED_MS = 80;  // the chip loses a finger for a moment now and then
  if (!there) {
    if (fingerDown && ms - fingerMs > LIFTED_MS) {
      circle.lift();
      fingerDown = false;
    }
    return false;
  }
  if (!fingerDown)
    downLitMs = litMs;  // the film ends where the finger came down: what was worth keeping was before that
  fingerDown = true;
  fingerMs = ms;
  if (!circle.at(x, y, ms))
    return false;
  Serial.printf("[replay] a circle backwards, in %lu ms\n", (unsigned long)(ms - circle.startedMs()));
  save(downLitMs);
  return true;
}
void boardReplayNoFinger() {
  circle.lift();
  fingerDown = false;
}
bool boardReplayDrawing() {
  return memory && circle.drawing() && millis() - fingerMs < 250;
}
bool boardReplayCurving() {
  return memory && fingerDown && circle.curving();
}

// ---- serial ----------------------------------------------------------------------------------------------------------------------------------
void boardReplaySaveNow() {
  save(litMs);
}

void boardReplayPrint() {
  Serial.printf("[replay] %s%s: %u of %u KB used, reaches back %.1f s; %u pictures taken, %u us each, at most %u; the GIF task had %u bytes of stack left; free: PSRAM %u, internal %u\n",
                memory ? "recording" : "not recording", saving ? ", saving" : "", memory ? (unsigned)(ring.usedWords() / 512) : 0u, memory ? (unsigned)(ringWords / 512) : 0u,
                memory ? (litMs - ring.baseMs) / 1000.0f : 0.0f, (unsigned)costTimes, costTimes ? (unsigned)(costUs / costTimes) : 0u, (unsigned)costMostUs, (unsigned)stackLeft,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  costTimes = costUs = costMostUs = 0;
}
