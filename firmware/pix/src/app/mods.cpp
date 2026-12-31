#include "mods.h"

#include <board_mods.h>
#include <esp_heap_caps.h>

#include "core.h"

// The points are in the Tamagotchi's record in RAM, and the program's own routine that adds to them names the record, the place in it and the
// limit:
//     ldr r1,=record;  ldr r2,[r1,#place];  add r0,r2;  ldr r2,=99999;  cmp r0,r2 ...
// It is there once in each version: in the Pix Party at 10000F9A (record 30001468, place 64h), in the Pix v3 at 10000D6A (30001360, 78h).
static uint32_t pointsAt = 0, pointsMost = 0;

static bool hasPoints() {
  static bool looked = false;
  if (looked)
    return pointsAt != 0;
  constexpr uint32_t PROGRAM = 0x10000000;
  constexpr int BYTES = 0x4000;
  uint8_t *code = (uint8_t *)heap_caps_malloc(BYTES, MALLOC_CAP_SPIRAM);
  if (!code)
    return false;
  if (arm_read(PROGRAM, code, BYTES) == 0) {
    looked = true;
    auto half = [&](int at) { return (uint32_t)(code[at] | code[at + 1] << 8); };
    auto literal = [&](int at) -> uint32_t {  // what an "ldr rN,=..." at `at` loads
      const int from = ((at + 4) & ~3) + (int)(half(at) & 0xFF) * 4;
      return from + 4 <= BYTES ? half(from) | half(from + 2) << 16 : 0;
    };
    for (int at = 0; at + 12 <= BYTES && !pointsAt; at += 2) {
      if (half(at) >> 8 == 0x49 && (half(at + 2) & 0xF83F) == 0x680A && half(at + 4) == 0x4410 && half(at + 6) >> 8 == 0x4A && half(at + 8) == 0x4290 && literal(at)) {
        pointsAt = literal(at) + (half(at + 2) >> 6 & 31) * 4;
        pointsMost = literal(at + 6);
      }
    }
  }
  heap_caps_free(code);
  return pointsAt != 0;
}

static bool points(BoardPoints *p) {
  if (!pix_power())  // the toy has switched itself off: the record is in its flash only, and read from there when it comes on
    return false;
  p->most = pointsMost;
  return arm_read(pointsAt, (uint8_t *)&p->now, sizeof p->now) == 0;
}

static void setPoints(uint32_t value) {
  arm_write(pointsAt, (const uint8_t *)&value, sizeof value);
}

void modsBegin() {
  static const BoardModsGame GAME = {hasPoints, points, setPoints, nullptr, nullptr};
  boardModsBegin(&GAME);
}
