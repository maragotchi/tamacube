#include "crash_log.h"

#include <Arduino.h>
#include <SD.h>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_private/panic_internal.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <time.h>

#include "version.h"
#include "core_exports.h"
#include "game.h"
#include "romcard.h"

constexpr const char *LOG_PATH = "/crashlog.txt";
constexpr const char *ENTRY = "Tamacube crash\n";  // each begins with it
constexpr int ENTRIES = 5;
constexpr size_t LOG_MAX = 8192;
constexpr uint32_t MAGIC = 0x48535243u;  // "CRSH"
constexpr int CALLS = 16;

struct Record {
  uint32_t magic, seconds, core, calls, call[CALLS];
  char text[120];
  uint32_t check;
};
RTC_NOINIT_ATTR static Record left;  // a restart of the program leaves this memory alone
static Record record;                // what was there at this start
static bool afterCrash = false, saved = false;

static uint32_t checkOf(const Record &r) {
  uint32_t sum = 0x9E3779B9u;
  const uint8_t *at = (const uint8_t *)&r;
  for (size_t i = 0; i < offsetof(Record, check); i++)
    sum = (sum ^ at[i]) * 16777619u;
  return sum;
}

// Runs in the crash: nothing here may allocate, wait or print.
static void onPanic(arduino_panic_info_t *info, void *) {
  const char *why = g_panic_abort && g_panic_abort_details ? g_panic_abort_details : info->reason;
  size_t n = 0;
  for (; why && why[n] && n < sizeof left.text - 1; n++)
    left.text[n] = why[n] < ' ' ? ' ' : why[n];
  memset(left.text + n, 0, sizeof left.text - n);
  left.seconds = (uint32_t)(esp_timer_get_time() / 1000000);
  left.core = info->core;
  left.calls = info->backtrace_len < CALLS ? info->backtrace_len : CALLS;
  for (uint32_t i = 0; i < CALLS; i++)
    left.call[i] = i < left.calls ? info->backtrace[i] : 0;
  left.magic = MAGIC;
  left.check = checkOf(left);
}

void crashLogBegin() {
  const esp_reset_reason_t reason = esp_reset_reason();
  afterCrash = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
  if (afterCrash && left.magic == MAGIC && left.calls <= CALLS && left.check == checkOf(left))
    record = left;
  left.magic = 0;
  set_arduino_panic_handler(onPanic, nullptr);
}

const char *crashLogError() {
  if (!afterCrash)
    return nullptr;
  const char *t = record.text;
  if (esp_reset_reason() != ESP_RST_PANIC || strstr(t, "wdt"))
    return "watchdog";
  if (strstr(t, "stack overflow"))
    return "stack overflow";
  if (!strncmp(t, "assert", 6))
    return "assert";
  if (!strncmp(t, "abort", 5))
    return "abort";
  return t[0] && strlen(t) <= 24 ? t : "unknown";
}

bool crashLogSaved() {
  return saved;
}

void crashLogSave(const char *mods) {
  if (!afterCrash || saved || !romIsOpen())
    return;
  char *log = (char *)heap_caps_malloc(LOG_MAX, MALLOC_CAP_SPIRAM);
  if (!log)
    return;
  char when[24] = "no clock", build[17] = "";
  const time_t now = time(nullptr);
  struct tm day;
  if (localtime_r(&now, &day) && day.tm_year >= 125)
    strftime(when, sizeof when, "%Y-%m-%d %H:%M", &day);
  esp_app_get_elf_sha256(build, sizeof build);
  const char *file = strrchr(game.path, '/');
  size_t n = snprintf(log, LOG_MAX, "%sWhen: %s\nError: %s\nReset: %d, core %u, after %u s\nVersion: %s, build %s\nApp: %s\nDevice: %s\nGame: %s, %s\nMods: %s\nCalls:", ENTRY, when,
                      record.text[0] ? record.text : "nothing was noted", (int)esp_reset_reason(), (unsigned)record.core, (unsigned)record.seconds, TAMA_EMU32_VERSION, build,
#ifdef TAMA_APP_MEETS
                      "Meets / On",
#else
                      "Tamagotchi",
#endif
#ifdef TAMA_BOARD_LCD154
                      "1.54",
#else
                      "2.16",
#endif
                      game.profile >= 0 ? ROM_PROFILES[game.profile].title : "unknown", file ? file + 1 : game.path, mods && mods[0] ? mods : "none");
  for (uint32_t i = 0; i < record.calls && n < LOG_MAX - 16; i++)
    n += snprintf(log + n, LOG_MAX - n, " %08x", (unsigned)record.call[i]);
  n += snprintf(log + n, LOG_MAX - n, "\n\n");
  // The ones from before, as many whole ones as are kept.
  File before = SD.open(LOG_PATH, FILE_READ);
  if (before) {
    const size_t got = before.read((uint8_t *)log + n, LOG_MAX - 1 - n);
    before.close();
    log[n + (got <= LOG_MAX - 1 - n ? got : 0)] = 0;
    char *at = log + n, *end = log + n;
    for (int i = 1; i < ENTRIES && !strncmp(at, ENTRY, strlen(ENTRY)); i++) {
      char *close = strstr(at, "\n\n");
      if (!close)
        break;
      at = end = close + 2;
    }
    n = end - log;
  }
  File out = SD.open(LOG_PATH, FILE_WRITE);
  saved = out && out.write((const uint8_t *)log, n) == n;
  if (out)
    out.close();
  heap_caps_free(log);
  Serial.printf("[crash] %s: %s, %s\n", record.text[0] ? record.text : "nothing was noted", LOG_PATH, saved ? "written" : "NOT written");
}
