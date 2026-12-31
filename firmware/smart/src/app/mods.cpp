#include "mods.h"

#include <board_mods.h>

#include "../core/smart_if.h"

// Two words of the game's RAM, the low one first; its status page has room for five digits. The game copies them to its own save when it saves.
constexpr int POINTS_LOW = 0x52C, POINTS_HIGH = 0x52D;
constexpr uint32_t POINTS_MOST = 99999;
// The number of the screen the game is on, in hex as the game counts them. 1000 to 81xx are its rooms, menus and shops, 9000 is the room asleep. On the
// others no game may be loaded yet: the settings (8310 comes at the very first start), the patch title 8400, "CONTINUE / RESET ALL" 8500.
constexpr int SCREEN_NUMBER = 0x494;

static bool inPlay() {
  const int screen = sm_peek(SCREEN_NUMBER) & 0xFFFF;
  return (screen >= 0x1000 && screen < 0x8200) || (screen & 0xF000) == 0x9000;
}

static bool points(BoardPoints *p) {
  if (!inPlay())
    return false;
  p->now = (uint32_t)(sm_peek(POINTS_LOW) & 0xFFFF) | (uint32_t)(sm_peek(POINTS_HIGH) & 0xFFFF) << 16;
  p->most = POINTS_MOST;
  return true;
}

static void setPoints(uint32_t value) {
  sm_poke(POINTS_LOW, (uint16_t)value);
  sm_poke(POINTS_HIGH, (uint16_t)(value >> 16));
}

void modsBegin() {
  static const BoardModsGame GAME = {[] { return true; }, points, setPoints, nullptr, nullptr};
  boardModsBegin(&GAME);
}
