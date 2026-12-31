#include "pacer.h"

#include "../core/smart_if.h"

constexpr uint64_t CYCLES_PER_US = 240;  // the chip's clock (CHIP_HZ in smart.ino)
constexpr uint64_t CYCLES_PER_MS = CYCLES_PER_US * 1000;
constexpr uint64_t SLICE_CYCLES = CYCLES_PER_MS * 10;        // 10 ms of emulated time per run
constexpr uint64_t LET_TIME_SLIP_LAG = CYCLES_PER_MS * 250;  // further behind than this: the rest of the time is let go
constexpr uint32_t MEASURE_US = 500000;

static float speed = 1.0f;
static uint64_t furthestBehind = 0;  // cycles
static volatile bool letGo = false;

void pacerLetGo() {
  letGo = true;
}

float pacerSpeed() {
  return speed;
}

uint32_t pacerFurthestBehindMs() {
  const uint32_t ms = (uint32_t)(furthestBehind / CYCLES_PER_MS);
  furthestBehind = 0;
  return ms;
}

static void measureSpeed(uint64_t nowUs, uint64_t cycles) {
  static uint64_t fromUs = 0, fromCycles = 0;
  if (nowUs - fromUs < MEASURE_US)
    return;
  speed = (float)(cycles - fromCycles) / (float)((nowUs - fromUs) * CYCLES_PER_US);
  fromUs = nowUs;
  fromCycles = cycles;
}

void pacerStep(bool menuOpen) {
  static uint64_t wall = 0, lastUs = 0;  // where the game's clock should be by now
  const uint64_t nowUs = esp_timer_get_time();
  const uint64_t cycles = sm_cycles();
  if (menuOpen || !lastUs || letGo) {
    lastUs = nowUs;
    wall = cycles;
    letGo = false;
  }
  wall += (nowUs - lastUs) * CYCLES_PER_US;
  lastUs = nowUs;
  measureSpeed(nowUs, cycles);

  if (sm_halted()) {  // the chip is stopped: its clock just catches up, however long the board napped
    if (cycles < wall)
      sm_run(wall);
    else
      delay(1);
  } else if (menuOpen) {
    delay(10);
  } else if (cycles < wall) {
    furthestBehind = max(furthestBehind, wall - cycles);
    if (wall - cycles > LET_TIME_SLIP_LAG)
      wall = cycles + LET_TIME_SLIP_LAG;
    sm_run(cycles + SLICE_CYCLES);
  } else {
    delay(1);  // ahead of real time (idle skipping makes this common): rest
  }
}
