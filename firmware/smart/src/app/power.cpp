#include "power.h"

#include <TamaBoard.h>
#include <esp_sleep.h>

#include "../core/smart_if.h"
#include "input.h"
#include "motion.h"
#include "pacer.h"
#include "romcache.h"
#include "screen.h"
#include "sound.h"

constexpr uint32_t SLEEP_CPU_MHZ = 80, AWAKE_CPU_MHZ = 240;
constexpr uint32_t BATTERY_CHECK_MS = 2000;
constexpr uint64_t CHIP_CYCLES_PER_US = 240;  // CHIP_HZ in smart.ino
constexpr uint64_t MIN_NAP_US = 5000, MAX_NAP_US = 400000;  // (the pacer brings the stopped chip's clock up to date after each)
constexpr uint32_t REST_MS = 10;                            // with USB connected: never nap, it kills the USB link until the next restart

static bool asleep = false, onBattery = false;
static uint64_t asleepUs = 0, napUs = 0, lastUs = 0;

uint32_t powerAsleepSeconds() {
  return (uint32_t)(asleepUs / 1000000);
}
uint32_t powerNapSeconds() {
  return (uint32_t)(napUs / 1000000);
}

static void setAsleep(bool now) {
  asleep = now;
  if (!now) {
    setCpuFrequencyMhz(AWAKE_CPU_MHZ);
    pacerLetGo();
  }
  soundSetAsleep(now);
  screenSetAsleep(now);
  motionSetAsleep(now);  // no steps with the screen off, as nothing is there to read the sensor while the board naps
  pmuBatteryScreenLit(!now);
  if (now)
    setCpuFrequencyMhz(SLEEP_CPU_MHZ);
  Serial.printf("[power] game %s\n", now ? "asleep" : "awake");
}

static void nap(uint64_t us) {
  esp_sleep_enable_timer_wakeup(us);
  // Key B belongs to the power chip and cannot end a nap: a press of it is read after this one (boardReadKeys keeps a tap made meanwhile).
  gpio_wakeup_enable((gpio_num_t)PIN_BTN_A, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable((gpio_num_t)PIN_BTN_C, GPIO_INTR_LOW_LEVEL);
#ifdef TAMA_BOARD_LCD154
  gpio_wakeup_enable((gpio_num_t)PIN_BTN_B, GPIO_INTR_LOW_LEVEL);  // here it is a pin as well
#endif
  esp_sleep_enable_gpio_wakeup();
  const uint64_t before = esp_timer_get_time();
  esp_light_sleep_start();
  napUs += esp_timer_get_time() - before;
  gpio_wakeup_disable((gpio_num_t)PIN_BTN_A);
#ifdef TAMA_BOARD_LCD154
  gpio_wakeup_disable((gpio_num_t)PIN_BTN_B);
#endif
  gpio_wakeup_disable((gpio_num_t)PIN_BTN_C);  // nothing of this may be left behind for the Tamagotchi app after a restart
  boardKeysNoInterrupt();    // the disarm leaves "low level" in the pin's interrupt type: TamaBoard has the story (15 November)
}

void powerStep(bool saveBusy) {
  const uint64_t nowUs = esp_timer_get_time();
  if (asleep && lastUs)
    asleepUs += nowUs - lastUs;
  lastUs = nowUs;

  // Any key wakes the panel the moment it goes down: a tap wakes the game, and a long hold opens the menu, which draws on the panel.
  const bool wanted = sm_sleeping() && !screenMenuOpen() && !inputKeyDown();
  if (wanted != asleep)
    setAsleep(wanted);
  if (!asleep)
    return;

  inputPoll();  // the renderer task, which normally does this, has stopped
  static uint32_t batteryCheckedAt = 0;
  const uint32_t ms = millis();
  if (!batteryCheckedAt || ms - batteryCheckedAt > BATTERY_CHECK_MS) {
    batteryCheckedAt = ms;
    const BatteryStatus b = pmuReadBattery();
    onBattery = b.present && !b.vbus;
  }

  const uint64_t napFor = sm_cycles_to_tick() / CHIP_CYCLES_PER_US;
  if (onBattery && sm_halted() && screenAsleepDone() && !saveBusy && !romCacheDirty() && !inputKeyDown() && napFor >= MIN_NAP_US)
    nap(min(napFor, MAX_NAP_US));
  else if (!Serial.available())
    delay(REST_MS);
}
