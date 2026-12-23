#pragma once
#include <math.h>
#include <stdint.h>

// The battery's percentage from its voltage (23 December 2026). The power chip's own number was never set up for the cell fitted here: it
// said 42 % with a third left, hung for hours around 20 %, and showed 99 % after a second on a charger. The curve below comes from seven
// logged runs of one board's cell (47 hours of them from full to empty). On a run it was not made from it stays within 1.5 points of an
// even fall, the chip's number within 14. The curve is much the same for any ordinary 3.7 V lithium cell, whatever its size. What a size
// changes is how far the lit screen pulls the voltage down and how far the charger lifts it, so each board measures those two on its own
// cell (sagMv, liftMv). No Arduino in here: the same code replays those logs on a PC.
class BatteryLevel {
public:
  struct Reading {
    int millivolts;
    bool screenLit;
    bool usb;
    bool charging;
    bool chargeDone;
  };

  // Goes on from a percentage shown before a restart (a game switch), so the number does not jump.
  void resume(float percent) {
    shown = percent;
  }

  // What this board measured on its cell before (kept in its settings).
  void setMeasured(float sag, float lift) {
    sagMv = within(sag, 0, SAG_MOST_MV);
    liftMv = within(lift, LIFT_LEAST_MV, LIFT_MOST_MV);
  }
  float measuredSag() const {
    return sagMv;
  }
  float measuredLift() const {
    return liftMv;
  }

  // Takes in one reading; returns the percentage to show, -1 while there is none.
  int update(uint32_t ms, const Reading &r) {
    if (r.millivolts < LOWEST_MV || r.millivolts > HIGHEST_MV)  // a failed I2C read comes back as 0
      return percent();
    const float minutes = started ? (ms - lastMs) / 60000.0f : 0;
    if (r.usb)
      onCharger(ms, r, minutes);
    else
      onBattery(ms, r, minutes);
    started = true;
    lastMs = ms;
    wasUsb = r.usb;
    return percent();
  }

  float exact() const {
    return shown;
  }

  static float fromRestVoltage(float mv) {
    static const struct {
      int16_t mv;
      int8_t percent;
    } CURVE[] = {{3300, 0},  {3450, 3},  {3480, 8},  {3520, 12}, {3560, 17}, {3600, 24}, {3630, 29}, {3660, 35}, {3700, 41}, {3740, 46}, {3780, 50},
                 {3830, 56}, {3860, 60}, {3890, 63}, {3920, 69}, {3950, 74}, {3980, 78}, {4010, 82}, {4040, 87}, {4070, 93}, {4100, 97}, {4125, 100}};
    constexpr int POINTS = sizeof CURVE / sizeof CURVE[0];
    if (mv <= CURVE[0].mv)
      return 0;
    for (int i = 1; i < POINTS; i++) {
      if (mv < CURVE[i].mv)
        return CURVE[i - 1].percent + (mv - CURVE[i - 1].mv) * (CURVE[i].percent - CURVE[i - 1].percent) / (CURVE[i].mv - CURVE[i - 1].mv);
    }
    return 100;
  }

private:
  static constexpr int LOWEST_MV = 2500, HIGHEST_MV = 4500;
  static constexpr float SMOOTH_MIN = 2;
  static constexpr float FALL_PER_MIN = 2;  // faster than any real drain (16 % an hour here), with room for a much smaller cell
  static constexpr float FAR_OFF = 10, FAR_OFF_MIN = 60;

  static constexpr uint32_t SETTLED_MS = 5000;  // after the screen went on or off: the voltage has followed
  static constexpr uint32_t PAIR_MS = 120000;   // the dark and the lit reading that are compared lie no further apart
  static constexpr float SAG_MOST_MV = 150, SAG_LEARN = 0.2f;

  static constexpr uint32_t LIFT_SETTLED_MS = 180000;  // the voltage goes on creeping up for minutes; the number waits that long
  static constexpr float LIFT_LEAST_MV = 20, LIFT_MOST_MV = 400;
  static constexpr int TOPPING_MV = 4170;  // from here the charger holds the voltage and the current tails off
  static constexpr float CHARGE_PER_MIN = 3, USUAL_CHARGE_PER_MIN = 0.7f, RATE_KNOWN_MIN = 10;
  static constexpr float ALMOST_FULL = 99;

  static float within(float v, float least, float most) {
    return v < least ? least : v > most ? most : v;
  }

  void onBattery(uint32_t ms, const Reading &r, float minutes) {
    if (wasUsb)
      settledAt = 0;
    measureSag(ms, r);
    const float rest = r.millivolts + (r.screenLit ? sagMv : 0);
    if (!started || wasUsb)
      restMv = rest;
    else
      restMv += (rest - restMv) * (1 - expf(-minutes / SMOOTH_MIN));
    restKnown = true;
    const float now = fromRestVoltage(restMv);
    if (shown < 0)
      shown = now;
    // The number only goes down. Far below the voltage for a whole hour, it was wrong to begin with (another cell, or a short charge that
    // was judged too low) and is put right; right after a charge the voltage is high for a while, which is what the hour is for.
    if (now < shown) {
      shown = fmaxf(now, shown - minutes * FALL_PER_MIN);
      aboveMin = 0;
    } else if (now > shown + FAR_OFF) {
      aboveMin += minutes;
      if (aboveMin >= FAR_OFF_MIN)
        shown = now;
    } else {
      aboveMin = 0;
    }
  }

  // The screen went on or off: the last settled reading before it against the first settled one after it.
  void measureSag(uint32_t ms, const Reading &r) {
    if (!started || wasUsb || r.screenLit != litNow) {
      litNow = r.screenLit;
      litChangedAt = ms;
      compared = false;
      return;
    }
    if (ms - litChangedAt < SETTLED_MS)
      return;
    if (!compared && settledAt && settledLit != litNow && ms - settledAt < PAIR_MS) {
      const float sag = litNow ? settledMv - r.millivolts : r.millivolts - settledMv;
      sagMv += (within(sag, 0, SAG_MOST_MV) - sagMv) * SAG_LEARN;
    }
    compared = true;
    settledLit = litNow;
    settledMv = r.millivolts;
    settledAt = ms ? ms : 1;
  }

  void onCharger(uint32_t ms, const Reading &r, float minutes) {
    aboveMin = 0;
    if (!started || !wasUsb) {
      pluggedAt = ms;
      liftWanted = started && restKnown;
      chargeMin = 0;
      topping = false;
    }
    if (r.chargeDone) {
      shown = 100;
      return;
    }
    if (!r.charging)  // on USB without charging: nothing to go by, the number stays
      return;
    if (liftWanted) {  // the charger has just come on: what does it add to the voltage
      if (ms - pluggedAt < LIFT_SETTLED_MS)
        return;
      liftWanted = false;
      if (r.millivolts < TOPPING_MV)
        liftMv = within(r.millivolts - restMv, LIFT_LEAST_MV, LIFT_MOST_MV);
    }
    const float now = fminf(ALMOST_FULL, fromRestVoltage(r.millivolts - liftMv));
    if (shown < 0)
      shown = now;
    if (chargeMin <= 0) {
      chargeFrom = shown;
      minutes = 0;
    }
    chargeMin += fmaxf(minutes, 0.001f);
    if (!topping && r.millivolts >= TOPPING_MV) {
      // The voltage says nothing from here on. The current falls off in proportion to what is still missing, starting from the rate the
      // charge has had until now: what is missing shrinks by the same share every minute, whatever the size of the cell.
      topping = true;
      const float rate = chargeMin >= RATE_KNOWN_MIN && shown > chargeFrom + 2 ? (shown - chargeFrom) / chargeMin : USUAL_CHARGE_PER_MIN;
      toppingMin = fmaxf(1, 100 - shown) / rate;
    }
    const float target = topping ? fminf(ALMOST_FULL, shown + (100 - shown) * (1 - expf(-minutes / toppingMin))) : now;
    if (target > shown)
      shown = fminf(target, shown + minutes * CHARGE_PER_MIN);
  }

  int percent() const {
    return shown < 0 ? -1 : (int)(shown + 0.5f);
  }

  float shown = -1, restMv = 0, aboveMin = 0;
  uint32_t lastMs = 0;
  bool started = false, wasUsb = false, restKnown = false;

  float sagMv = 30, settledMv = 0;  // 30: the cell of the logged runs, until this board has measured its own
  bool litNow = false, settledLit = false, compared = false;
  uint32_t litChangedAt = 0, settledAt = 0;

  float liftMv = 200, chargeFrom = 0, chargeMin = 0, toppingMin = 1;  // 200: the same cell on a computer's USB port
  bool liftWanted = false, topping = false;
  uint32_t pluggedAt = 0;
};
