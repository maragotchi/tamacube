#include "board_pace.h"

#include <driver/gptimer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

// Above the apps' own tasks (the sound has 2 or 3), below the system's.
constexpr UBaseType_t FIRST = 6;

int boardGoFirst() {
  const UBaseType_t before = uxTaskPriorityGet(nullptr);
  if (before < FIRST)
    vTaskPrioritySet(nullptr, FIRST);
  return (int)before;
}
void boardGoFirstEnd(int before) {
  if (before < (int)FIRST)
    vTaskPrioritySet(nullptr, (UBaseType_t)before);
}

// FreeRTOS sleeps by the millisecond, so one of the chip's timers wakes the task: one for each core, so that the interrupt comes where the task is.
constexpr int WAKING_US = 10;    // from the interrupt until the task runs, and some to spare: the rest is waited out on the spot
constexpr int SHORTEST_US = 25;  // less is not worth it
struct Alarm {
  gptimer_handle_t timer = nullptr;
  SemaphoreHandle_t rang = nullptr;
  bool tried = false;
};
static Alarm alarms[portNUM_PROCESSORS];

static bool IRAM_ATTR ring(gptimer_handle_t, const gptimer_alarm_event_data_t *, void *of) {
  BaseType_t wakes = pdFALSE;
  xSemaphoreGiveFromISR(((Alarm *)of)->rang, &wakes);
  return wakes == pdTRUE;
}
static bool ready(Alarm &a) {
  if (a.tried)
    return a.timer;
  a.tried = true;
  a.rang = xSemaphoreCreateBinary();
  gptimer_config_t config = {};
  config.clk_src = GPTIMER_CLK_SRC_DEFAULT;
  config.direction = GPTIMER_COUNT_UP;
  config.resolution_hz = 1000000;
  gptimer_handle_t timer = nullptr;
  gptimer_event_callbacks_t calls = {};
  calls.on_alarm = ring;
  if (a.rang && gptimer_new_timer(&config, &timer) == ESP_OK && gptimer_register_event_callbacks(timer, &calls, &a) == ESP_OK && gptimer_enable(timer) == ESP_OK &&
      gptimer_start(timer) == ESP_OK)
    a.timer = timer;  // (without one the time is waited out on the spot)
  return a.timer;
}

void boardSleepUntil(int64_t when) {
  const int left = (int)(when - esp_timer_get_time());
  Alarm &a = alarms[xPortGetCoreID()];
  if (left > SHORTEST_US && ready(a)) {
    uint64_t now = 0;
    gptimer_get_raw_count(a.timer, &now);
    gptimer_alarm_config_t alarm = {};
    alarm.alarm_count = now + left - WAKING_US;
    xSemaphoreTake(a.rang, 0);  // one that came too late the last time
    gptimer_set_alarm_action(a.timer, &alarm);
    xSemaphoreTake(a.rang, pdMS_TO_TICKS(left / 1000 + 2));
  }
  while (esp_timer_get_time() < when)
    ;
}
