#include "board_mods.h"

#include <Preferences.h>

#include "board_replay.h"

static const char *const NVS_NAMESPACE = "tama";  // the one every app has its settings in
static const char *const KEYS[MOD_COUNT] = {"modpet", "modezg", "modreplay"};
static int8_t state[MOD_COUNT] = {-1, -1, -1};  // read once: the games ask on every pass
static const BoardModsGame *running = nullptr;
static uint32_t news = 0;

void boardModsBegin(const BoardModsGame *game) {
  running = game;
}

bool boardModOn(BoardMod mod) {
  if (state[mod] < 0) {
    Preferences nvs;
    state[mod] = nvs.begin(NVS_NAMESPACE, true) && nvs.getBool(KEYS[mod], false) ? 1 : 0;
    nvs.end();
  }
  return state[mod] == 1;
}

void boardModSet(BoardMod mod, bool on) {
  if (boardModOn(mod) == on)
    return;
  state[mod] = on ? 1 : 0;
  news++;
  Preferences nvs;
  if (nvs.begin(NVS_NAMESPACE, false))
    nvs.putBool(KEYS[mod], on);
  nvs.end();
  Serial.printf("[mods] %s: %s\n", MOD_NAMES[mod], on ? "on" : "off");
  if (running && running->changed)
    running->changed(mod);
}

uint32_t boardModsNews() {
  return news;
}

// ---- Ezgotchi -----------------------------------------------------------------------------------------------------------------------------
static bool pointsNow(BoardPoints *p) {
  return running && running->hasPoints() && running->points(p) && p->now <= p->most;
}

bool boardEzgotchiShown() {
  return boardModOn(MOD_EZGOTCHI) && running && running->hasPoints();
}

static void withCommas(uint32_t n, char *out, size_t size) {
  if (n >= 1000000)
    snprintf(out, size, "%u,%03u,%03u", (unsigned)(n / 1000000), (unsigned)(n / 1000 % 1000), (unsigned)(n % 1000));
  else if (n >= 1000)
    snprintf(out, size, "%u,%03u", (unsigned)(n / 1000), (unsigned)(n % 1000));
  else
    snprintf(out, size, "%u", (unsigned)n);
}

void boardEzgotchiValue(char *out, size_t size) {
  BoardPoints p;
  char number[16];
  if (pointsNow(&p)) {
    withCommas(p.now, number, sizeof number);
    snprintf(out, size, p.now < 100000000 ? "%s G" : "%s", number);  // (nine digits, only in the Tama-Go and the Friends: no room for the G)
  } else {
    strlcpy(out, "", size);
  }
}

const char *boardEzgotchiGive() {
  BoardPoints p;
  if (!pointsNow(&p)) {
    Serial.println("[mods] Ezgotchi: no points to be found yet");
    return "Not yet: play on for a moment first.";
  }
  if (p.now >= p.most) {
    Serial.println("[mods] Ezgotchi: this game holds no more");
    return "This game holds no more points.";
  }
  const uint32_t now = p.most - p.now > EZGOTCHI_POINTS ? p.now + EZGOTCHI_POINTS : p.most;
  running->setPoints(now);
  Serial.printf("[mods] Ezgotchi: %u -> %u G\n", (unsigned)p.now, (unsigned)now);
  return nullptr;
}

// ---- the web page -------------------------------------------------------------------------------------------------------------------------
static void report() {
  BoardPoints p = {0, 0};
  const bool known = pointsNow(&p);
  char points[16] = "none";  // a game without points; "later" when they can't be told yet
  if (known)
    snprintf(points, sizeof points, "%u", (unsigned)p.now);
  else if (running && running->hasPoints())
    strlcpy(points, "later", sizeof points);
  Serial.printf("[mods] pet=%d ezgotchi=%d replay=%d canpet=%d points=%s most=%u\n", boardModOn(MOD_TAP_TO_PET), boardModOn(MOD_EZGOTCHI), boardModOn(MOD_REPLAY),
                running && running->canPet && running->canPet(), points, (unsigned)p.most);
}

void boardModsCommand(const char *rest) {
  if (!strcmp(rest, "32"))
    return boardReplaySaveNow();
  if (!strcmp(rest, "33"))
    return boardReplayPrint();
  if (running && running->command && running->command(rest)) {
    report();
    return;
  }
  const int mod = rest[0] - '1';
  if (mod >= 0 && mod < MOD_COUNT && (rest[1] == '0' || rest[1] == '1'))
    boardModSet((BoardMod)mod, rest[1] == '1');
  report();
}

// ---- where a game keeps its record --------------------------------------------------------------------------------------------------------------
// How much a place looks like the page: 2 for a byte that is the same and says something, -1 for one that differs. Tried on 1,790 saved
// moments of the 19 Epson images there are: it never took a wrong place, and found none only on the start-up screens and before a new game's
// first save, where the record is not in RAM or not on the page yet (docs/MODS.md).
int boardFindRecord(const uint8_t *saved, int savedBytes, const uint8_t *ram, int ramBytes, int step) {
  constexpr int ENOUGH = 10, AHEAD = 20;
  int best = -30000, second = -30000, found = -1;
  for (int at = 0; at + savedBytes <= ramBytes; at += step) {
    int score = 0;
    for (int i = 0; i < savedBytes; i++) {
      const uint8_t s = saved[i];
      if (s != ram[at + i])
        score--;
      else if (s != 0 && s != 0xFF)
        score += 2;
    }
    if (score > best) {
      second = best;
      best = score;
      found = at;
    } else if (score > second) {
      second = score;
    }
  }
  return best >= ENOUGH && best - second >= AHEAD ? found : -1;
}
