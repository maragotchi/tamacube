#include "TamaBoard.h"

#include <Preferences.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <soc/gpio_struct.h>

#include "battery_level.h"
#include "es8311/es8311.h"

#ifndef TAMA_BOARD_DEVKIT
#ifndef TAMA_BOARD_LCD154

// ---- AXP2101 registers used here ----------------------------------------------------------------------------------
namespace {
constexpr uint8_t REG_STATUS1 = 0x00;        // bit 3 battery present, bit 5 VBUS good
constexpr uint8_t REG_STATUS2 = 0x01;        // bits 7:5 charge state (1 = charging), bits 2:0 the charger's stage
constexpr uint8_t CHARGE_DONE = 4;           // that stage: the cell is full
constexpr uint8_t REG_POWER_ON_REASON = 0x20, REG_POWER_OFF_REASON = 0x21;  // why the chip last switched on / off
constexpr uint8_t REG_COMMON_CONFIG = 0x10;  // bit 0 = soft power off
constexpr uint8_t REG_ADC_ENABLE = 0x30;     // bit 0 = battery voltage ADC
constexpr uint8_t REG_IRQ_ENABLE2 = 0x42;    // bits 1:0 = power key press / release interrupts
constexpr uint8_t REG_IRQ_STATUS2 = 0x49;    // bit 1 = key pressed, bit 0 = key released
constexpr uint8_t REG_VBAT_HIGH = 0x34;
constexpr uint8_t REG_VBAT_LOW = 0x35;
constexpr uint8_t REG_GAUGE_PERCENT = 0xA4;

constexpr uint32_t KEY_POLL_US = 20000;  // the power key's interrupt flags are read at most this often
constexpr uint32_t AMP_SETTLE_MS = 30;   // after the codec starts, before the speaker amplifier is switched on
}  // namespace

uint8_t pmuRead(uint8_t reg) {
  Wire.beginTransmission(PMU_I2C_ADDRESS);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom((uint8_t)PMU_I2C_ADDRESS, (uint8_t)1);
  return Wire.available() ? Wire.read() : 0;
}

void pmuWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(PMU_I2C_ADDRESS);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

// The percentage shown last, kept through a restart of the program (a game switch); a power-off clears it, and it starts from the voltage.
constexpr uint32_t LEVEL_KEPT = 0xBA77E201;
RTC_NOINIT_ATTR static uint32_t levelKept, levelTenths, levelCheck;
static volatile bool batteryScreenLit = true;

void pmuBatteryScreenLit(bool lit) {
  batteryScreenLit = lit;
}

// What this board measured on its cell (battery_level.h): one byte each in its settings, in steps of 2 mV.
constexpr const char *SAG_KEY = "batt_sag", *LIFT_KEY = "batt_lift";
constexpr int MEASURED_STEP_MV = 2, MEASURED_NEWS = 3;  // written again only when it moved by more than this many steps

static int batteryPercent(const BatteryStatus &b, bool chargeDone) {
  static BatteryLevel level;
  static int sagKept = -1, liftKept;
  static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;  // the game's loop and the USB drive's task both read the battery
  const auto steps = [](float mv) { return (int)(mv / MEASURED_STEP_MV + 0.5f); };
  if (sagKept < 0) {
    int sag = steps(level.measuredSag()), lift = steps(level.measuredLift());
    Preferences nvs;
    if (nvs.begin("tama", true)) {
      sag = nvs.getUChar(SAG_KEY, sag);
      lift = nvs.getUChar(LIFT_KEY, lift);
    }
    nvs.end();
    level.setMeasured(sag * MEASURED_STEP_MV, lift * MEASURED_STEP_MV);
    if (levelKept == LEVEL_KEPT && levelTenths <= 1000 && levelCheck == ~levelTenths)
      level.resume(levelTenths / 10.0f);
    liftKept = lift;
    sagKept = sag;
  }
  portENTER_CRITICAL(&lock);
  const int percent = level.update(millis(), {b.millivolts, batteryScreenLit, b.vbus, b.charging, chargeDone});
  if (percent >= 0) {
    levelTenths = (uint32_t)(level.exact() * 10 + 0.5f);
    levelCheck = ~levelTenths;
    levelKept = LEVEL_KEPT;
  }
  const int sag = steps(level.measuredSag()), lift = steps(level.measuredLift());
  const bool news = abs(sag - sagKept) > MEASURED_NEWS || abs(lift - liftKept) > MEASURED_NEWS;
  if (news) {
    sagKept = sag;
    liftKept = lift;
  }
  portEXIT_CRITICAL(&lock);
  if (news) {  // rarely: a new cell or another charger
    Preferences nvs;
    if (nvs.begin("tama", false)) {
      nvs.putUChar(SAG_KEY, (uint8_t)sag);
      nvs.putUChar(LIFT_KEY, (uint8_t)lift);
    }
    nvs.end();
    Serial.printf("[batt] this cell: the screen pulls it down %d mV, the charger lifts it %d mV\n", sag * MEASURED_STEP_MV, lift * MEASURED_STEP_MV);
  }
  return percent;
}

BatteryStatus pmuReadBattery() {
  const uint8_t s1 = pmuRead(REG_STATUS1), s2 = pmuRead(REG_STATUS2), percent = pmuRead(REG_GAUGE_PERCENT);
  BatteryStatus b;
  b.present = (s1 & 0x08) != 0;
  b.vbus = (s1 & 0x20) != 0;
  b.charging = (s2 >> 5) == 1;
  b.gaugePercent = !b.present ? -1 : (percent > 100 ? 100 : (int8_t)percent);
  b.millivolts = (uint16_t)(((pmuRead(REG_VBAT_HIGH) & 0x1F) << 8) | pmuRead(REG_VBAT_LOW));
  b.percent = b.present ? (int8_t)batteryPercent(b, b.vbus && (s2 & 0x07) == CHARGE_DONE) : -1;
  return b;
}

void pmuReadPowerReasons(uint8_t *on, uint8_t *off) {
  *on = pmuRead(REG_POWER_ON_REASON);
  *off = pmuRead(REG_POWER_OFF_REASON);
}

void pmuSoftOff() {
  pmuWrite(REG_COMMON_CONFIG, pmuRead(REG_COMMON_CONFIG) | 0x01);
}

// The key pins and the light sleep (found 15 November, the Pix app restarting whenever key C was held). A light sleep arms keys A
// and C as wake-up pins with gpio_wakeup_enable(pin, low level), which also writes "low level" into the pin's interrupt type, and
// gpio_wakeup_disable leaves it there. That alone does nothing: the pin's interrupt is not enabled. But a restart of the program
// (the menu's, a crash's) does not reset the pin registers, and Arduino's pinMode keeps the type it finds and enables the pin's
// interrupt whenever that type is not "none". From then on a held key is an interrupt that never ends: the touch pin's interrupt
// service (the only one attached) finds no handler for the key and returns into the same interrupt, until the interrupt watchdog
// restarts the chip 0.3 s later, and again at every start for as long as the key is held. So the type and the enable are cleared
// here, at every start before pinMode, and by the apps after every sleep.
bool boardKeysNoInterrupt() {
  bool left = false;
  for (const int pin : {PIN_BTN_A, PIN_BTN_C}) {
    if (GPIO.pin[pin].int_type || GPIO.pin[pin].int_ena)
      left = true;
    gpio_intr_disable((gpio_num_t)pin);
    gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
  }
  return left;
}

void boardKeyPinState(int *typeA, int *enableA, int *typeC, int *enableC) {
  *typeA = GPIO.pin[PIN_BTN_A].int_type;
  *enableA = GPIO.pin[PIN_BTN_A].int_ena;
  *typeC = GPIO.pin[PIN_BTN_C].int_type;
  *enableC = GPIO.pin[PIN_BTN_C].int_ena;
}

void boardBegin() {
  int typeA, enableA, typeC, enableC;
  boardKeyPinState(&typeA, &enableA, &typeC, &enableC);
  if (boardKeysNoInterrupt())  // before anything attaches a pin interrupt
    Serial.printf("[board] key pins had interrupt settings left from before this start (A type %d enable %d, C type %d enable %d): "
                  "cleared\n", typeA, enableA, typeC, enableC);
  Wire.begin(IIC_SDA, IIC_SCL);
  Wire.setClock(400000);
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0)
      Serial.printf("[i2c] device at 0x%02x\n", addr);
  }
  pmuWrite(REG_ADC_ENABLE, pmuRead(REG_ADC_ENABLE) | 0x01);    // battery voltage ADC on
  pmuWrite(REG_IRQ_ENABLE2, pmuRead(REG_IRQ_ENABLE2) | 0x03);  // power key press / release interrupts on
  pmuWrite(REG_IRQ_STATUS2, 0xFF);                             // clear anything pending
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_C, INPUT_PULLUP);
}

RawKeys boardReadKeys() {
  static bool powerKeyDown = false, tapEnds = false;
  static uint64_t lastPollUs = 0;
  const uint64_t now = esp_timer_get_time();
  if (now - lastPollUs > KEY_POLL_US) {
    lastPollUs = now;
    if (tapEnds) {  // the tap below was down for one read
      powerKeyDown = false;
      tapEnds = false;
    }
    const uint8_t flags = pmuRead(REG_IRQ_STATUS2);
    if (flags & 0x03) {
      if ((flags & 0x03) == 0x03 && !powerKeyDown) {
        // Pressed and released between two reads (the chip keeps both flags): a tap while this chip slept. Down for this read, up at
        // the next, where it used to be lost.
        powerKeyDown = true;
        tapEnds = true;
      } else {
        if (flags & 0x02)
          powerKeyDown = true;  // negative edge: pressed
        if (flags & 0x01)
          powerKeyDown = false;  // positive edge: released
      }
      pmuWrite(REG_IRQ_STATUS2, flags & 0x03);
    }
  }
  RawKeys k;
  k.a = digitalRead(PIN_BTN_A) == LOW;
  k.b = powerKeyDown;
  k.c = digitalRead(PIN_BTN_C) == LOW;
  return k;
}

#else  // TAMA_BOARD_LCD154: no power chip; the battery on an ADC pin, the power held on by a GPIO, three keys on GPIOs

#include <driver/usb_serial_jtag.h>

namespace {
constexpr uint32_t AMP_SETTLE_MS = 30;  // after the codec starts, before the speaker amplifier is switched on
constexpr int BATTERY_DIVIDER = 3;      // the ADC sees a third of the cell (Waveshare's factory code)
constexpr int CELL_PRESENT_MV = 2800;   // below this no cell is fitted (or it is flat beyond use)

// The PWR key switches the regulator on only while it is held; PIN_BAT_EN keeps it on after that. So it goes high before setup() runs,
// and it is held through a software restart (a game switch, the menu's restart): released there, the power would drop on battery.
struct PowerHold {
  PowerHold() {
    gpio_set_level((gpio_num_t)PIN_BAT_EN, 1);  // high before the hold from the last run lets go: no gap on battery
    gpio_set_direction((gpio_num_t)PIN_BAT_EN, GPIO_MODE_OUTPUT);
    gpio_hold_dis((gpio_num_t)PIN_BAT_EN);
    gpio_hold_en((gpio_num_t)PIN_BAT_EN);
  }
} powerHold;

// The cell's charge from its voltage at rest: a typical lithium cell's curve, in 10 % steps from 3.30 V to 4.15 V.
int percentFromMillivolts(int mv) {
  static const uint16_t curve[11] = {3300, 3550, 3650, 3700, 3740, 3780, 3830, 3890, 3960, 4050, 4150};
  if (mv <= curve[0])
    return 0;
  for (int i = 1; i < 11; i++) {
    if (mv < curve[i])
      return (i - 1) * 10 + (mv - curve[i - 1]) * 10 / (curve[i] - curve[i - 1]);
  }
  return 100;
}

int batteryMillivolts() {
  uint32_t sum = 0;
  for (int i = 0; i < 4; i++)
    sum += analogReadMilliVolts(PIN_BAT_ADC);
  return (int)(sum / 4) * BATTERY_DIVIDER;
}

// No pin sees the USB power itself, and the charger's status pin only says "charging": with a full cell the device would take itself to
// be on battery. A computer is noticed by its USB traffic. A wall charger joins the two data lines together: the chip pulls D+ up (as
// every USB device does), and then D- is up as well. On a computer, or with nothing plugged in, D- is down.
bool chargerOnDataLines() {
  constexpr gpio_num_t DM = GPIO_NUM_19, DP = GPIO_NUM_20;  // the chip's fixed USB pins; only looked at, the USB port keeps them
  gpio_input_enable(DM);
  gpio_input_enable(DP);
  gpio_pulldown_en(DM);  // weak: nothing plugged in reads as down
  delayMicroseconds(20);
  for (int i = 0; i < 8; i++) {  // both up at once is no USB signal: every look has to see it
    if (!gpio_get_level(DM) || !gpio_get_level(DP))
      return false;
    delayMicroseconds(10);
  }
  return true;
}

// Bit 0 the charger charges, bit 1 a computer talks to the port, bit 2 a wall charger on the data lines.
uint8_t powerSigns() {
  return (uint8_t)((digitalRead(PIN_CHG_STAT) == LOW ? 1 : 0) | (usb_serial_jtag_is_connected() ? 2 : 0) | (chargerOnDataLines() ? 4 : 0));
}

bool usbPowered() {
  return powerSigns() != 0;
}
}  // namespace

// No power chip: register 0 is made up from the readings above (bit 3 a cell is fitted, bit 5 USB power), so the power saver and
// everyone else who reads it see the same as on the 2.16. Register 1 is what the USB bit was made from (powerSigns), for the battery's
// status line. Everything else reads 0.
uint8_t pmuRead(uint8_t reg) {
  if (reg == 0x01)
    return powerSigns();
  if (reg != 0x00)
    return 0;
  return (uint8_t)((batteryMillivolts() >= CELL_PRESENT_MV ? 0x08 : 0) | (usbPowered() ? 0x20 : 0));
}
void pmuWrite(uint8_t, uint8_t) {}

BatteryStatus pmuReadBattery() {
  BatteryStatus b;
  b.millivolts = (uint16_t)batteryMillivolts();
  b.present = b.millivolts >= CELL_PRESENT_MV;
  b.vbus = usbPowered();
  b.charging = digitalRead(PIN_CHG_STAT) == LOW;
  b.percent = b.present ? (int8_t)percentFromMillivolts(b.millivolts) : -1;
  b.gaugePercent = -1;
  return b;
}

void pmuBatteryScreenLit(bool) {}

void pmuReadPowerReasons(uint8_t *on, uint8_t *off) {
  *on = 0;
  *off = 0;
}

// Lets go of the power: on battery everything goes dark (PWR switches it on again). On USB it stays powered: the caller goes on to
// deep sleep. The PWR key keeps the power on by itself while it is down, and it is the key that chose "Power off": waits until it is let
// go, or the deep sleep would start with it down and it would switch the device straight on again.
void pmuSoftOff() {
  gpio_hold_dis((gpio_num_t)PIN_BAT_EN);
  gpio_set_level((gpio_num_t)PIN_BAT_EN, 0);
  while (digitalRead(PIN_BTN_B) == LOW)
    delay(10);
}

// The same light-sleep leftover as on the 2.16 (see there); here B is a pin and a wake-up key like the other two.
bool boardKeysNoInterrupt() {
  bool left = false;
  for (const int pin : {PIN_BTN_A, PIN_BTN_B, PIN_BTN_C}) {
    if (GPIO.pin[pin].int_type || GPIO.pin[pin].int_ena)
      left = true;
    gpio_intr_disable((gpio_num_t)pin);
    gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
  }
  return left;
}

void boardKeyPinState(int *typeA, int *enableA, int *typeC, int *enableC) {
  *typeA = GPIO.pin[PIN_BTN_A].int_type;
  *enableA = GPIO.pin[PIN_BTN_A].int_ena;
  *typeC = GPIO.pin[PIN_BTN_C].int_type;
  *enableC = GPIO.pin[PIN_BTN_C].int_ena;
}

void boardBegin() {
  int typeA, enableA, typeC, enableC;
  boardKeyPinState(&typeA, &enableA, &typeC, &enableC);
  if (boardKeysNoInterrupt())
    Serial.printf("[board] key pins had interrupt settings left from before this start (A type %d enable %d, C type %d enable %d): "
                  "cleared\n", typeA, enableA, typeC, enableC);
  Wire.begin(IIC_SDA, IIC_SCL);
  Wire.setClock(400000);
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0)
      Serial.printf("[i2c] device at 0x%02x\n", addr);
  }
  pinMode(PIN_CHG_STAT, INPUT_PULLUP);
  analogSetPinAttenuation(PIN_BAT_ADC, ADC_11db);
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_B, INPUT_PULLUP);
  pinMode(PIN_BTN_C, INPUT_PULLUP);
  const BatteryStatus b = pmuReadBattery();
  Serial.printf("[power] cell %u mV (%s), charging %d, USB %d\n", b.millivolts, b.present ? "fitted" : "none", b.charging, b.vbus);
}

RawKeys boardReadKeys() {
  RawKeys k;
  k.a = digitalRead(PIN_BTN_A) == LOW;
  k.b = digitalRead(PIN_BTN_B) == LOW;
  k.c = digitalRead(PIN_BTN_C) == LOW;
  return k;
}

#endif  // TAMA_BOARD_LCD154

static es8311_handle_t codec = NULL;
static uint32_t codecRate = 0;
static uint8_t codecVolume = 0;
static bool codecStandby = false;

// The codec's playback set-up, from its reset: at start and after a standby.
static bool codecConfigure() {
  const es8311_clock_config_t clock = {.mclk_inverted = false,
                                       .sclk_inverted = false,
                                       .mclk_from_mclk_pin = true,
                                       .mclk_frequency = (int)(codecRate * 256),
                                       .sample_frequency = (int)codecRate};
  bool ok = es8311_init(codec, &clock, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) == ESP_OK;
  ok = es8311_sample_frequency_config(codec, clock.mclk_frequency, clock.sample_frequency) == ESP_OK && ok;
  ok = es8311_microphone_config(codec, false) == ESP_OK && ok;
  ok = es8311_voice_volume_set(codec, codecVolume, NULL) == ESP_OK && ok;
  // The codec keeps its registers through a restart and a flash (it has power as long as the cell does), and its reset leaves the mute as
  // it was: firmware that had muted it would leave every game silent.
  ok = es8311_voice_mute(codec, false) == ESP_OK && ok;
  return ok;
}

static bool codecWrite(uint8_t reg, uint8_t value) {
  const uint8_t bytes[2] = {reg, value};
  return i2cWrite(0, ES8311_ADDRESS_0, bytes, sizeof bytes, 1000) == ESP_OK;
}

int boardAudioReadRegisters(uint8_t *out, int count) {
  if (!codec)
    return 0;
  for (int reg = 0; reg < count; reg++) {
    const uint8_t address = (uint8_t)reg;
    size_t got = 0;
    if (i2cWriteReadNonStop(0, ES8311_ADDRESS_0, &address, 1, out + reg, 1, 1000, &got) != ESP_OK || got != 1)
      return reg;
  }
  return count;
}

bool boardAudioStandby() {
  if (!codec || codecStandby)
    return codecStandby;
  pinMode(PA, OUTPUT);
  digitalWrite(PA, LOW);  // first: the codec's output going down while the amplifier is on is heard
  // The codec's own power-down order (as Espressif's audio framework suspends it): both volumes to nothing, the microphone input,
  // the converters and their references off; then its clocks off and the last reference (VMID) down.
  static const uint8_t writes[][2] = {{0x32, 0x00}, {0x17, 0x00}, {0x0E, 0xFF}, {0x12, 0x02}, {0x14, 0x00}, {0x0D, 0xFA},
                                      {0x15, 0x00}, {0x37, 0x08}, {0x45, 0x01}, {0x01, 0x00}, {0x0D, 0xFC}};
  bool ok = true;
  for (const auto &w : writes)
    ok = codecWrite(w[0], w[1]) && ok;
  codecStandby = true;  // also after a failed write: the resume starts from the codec's reset whatever state this left
  return ok;
}

bool boardAudioResume() {
  if (!codec || !codecStandby)
    return codec != NULL;
  codecStandby = false;
  const bool pulls = codecWrite(0x45, 0x00);  // the one register of the standby that the codec's reset leaves as it is
  return codecConfigure() && pulls;
}

bool boardAudioBegin(I2SClass &i2s, uint32_t rate, uint8_t volume, const char *tag) {
  i2s.setPins(PIN_ES7210_BCLK, PIN_ES7210_LRCK, PIN_ES8311_DOUT, PIN_ES7210_DIN, PIN_ES7210_MCLK);
  if (!i2s.begin(I2S_MODE_STD, rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.printf("[%s] i2s begin failed\n", tag);
    return false;
  }
  pinMode(PA, OUTPUT);
  digitalWrite(PA, LOW);  // the amplifier stays off while the codec starts
  codec = es8311_create(0, ES8311_ADDRESS_0);
  if (!codec) {
    Serial.printf("[%s] es8311 not found\n", tag);
    return false;
  }
  codecRate = rate;
  codecVolume = volume;
  codecStandby = false;
  codecConfigure();
  delay(AMP_SETTLE_MS);  // the codec's output settles on the silence I2S is sending
  digitalWrite(PA, HIGH);
  return true;
}

void boardAudioOff() {
  pinMode(PA, OUTPUT);
  digitalWrite(PA, LOW);
}

int boardAudioSetVolume(uint8_t volume) {
  if (!codec)
    return -1;
  codecVolume = volume;  // a standby's resume sets it again
  es8311_voice_volume_set(codec, volume, NULL);
  int now = -1;
  es8311_voice_volume_get(codec, &now);
  return now;
}

bool boardMicOn() {
  // As Espressif's driver sets it up for 16-bit I2S, the clocks given to it (256 x the rate), with the first two microphones only.
  static const uint8_t writes[][2] = {
      {0x00, 0xFF}, {0x00, 0x32},                              // its reset
      {0x01, 0x34},                                            // the clocks of microphones 1 and 2
      {0x09, 0x30}, {0x0A, 0x30},                              // its start-up times
      {0x23, 0x2A}, {0x22, 0x0A}, {0x21, 0x2A}, {0x20, 0x0A},  // the high-pass filters
      {0x11, 0x60}, {0x12, 0x00},                              // 16 bits, plain I2S
      {0x40, 0xC3}, {0x41, 0x70}, {0x42, 0x70},                // the references; 2.87 V for the microphones
      {0x43, 0x1A}, {0x44, 0x1A}, {0x45, 0x00}, {0x46, 0x00},  // 30 dB for 1 and 2, 3 and 4 off
      {0x47, 0x08}, {0x48, 0x08}, {0x49, 0xFF}, {0x4A, 0xFF},  // their power
      {0x07, 0x20}, {0x02, 0xC1}, {0x04, 0x01}, {0x05, 0x00},  // the dividers for 256 clocks a sample
      {0x06, 0x04}, {0x4B, 0x0F}, {0x4C, 0xFF},
      {0x00, 0x71}, {0x00, 0x41}};                             // and go
  bool ok = true;
  for (const auto &w : writes)
    ok = i2cWrite(0, ES7210_I2C_ADDRESS, w, sizeof w, 1000) == ESP_OK && ok;
  return ok;
}

void boardMicOff() {
  // The same register writes as the ES7210 driver's stop function: every channel's power, the references and the clocks off.
  static const uint8_t writes[][2] = {{0x47, 0xFF}, {0x48, 0xFF}, {0x49, 0xFF}, {0x4A, 0xFF}, {0x4B, 0xFF},
                                      {0x4C, 0xFF}, {0x40, 0xC0}, {0x01, 0x7F}, {0x06, 0x07}};
  for (const auto &w : writes) {
    Wire.beginTransmission(ES7210_I2C_ADDRESS);
    Wire.write(w[0]);
    Wire.write(w[1]);
    Wire.endTransmission();
  }
  Wire.beginTransmission(ES7210_I2C_ADDRESS);
  Wire.write(0x06);
  Wire.endTransmission(false);
  Wire.requestFrom((uint8_t)ES7210_I2C_ADDRESS, (uint8_t)1);
  Serial.printf("[mic] ES7210 powered down (reg 0x06 reads %02x, should be 07)\n", Wire.available() ? Wire.read() : -1);
}

#else  // TAMA_BOARD_DEVKIT: no power chip, no codec, no microphone; three keys on GPIOs and a piezo

// No battery: register 0 reads "VBUS good, no cell", so the power saver treats the board as always on USB.
uint8_t pmuRead(uint8_t reg) {
  return reg == 0x00 ? 0x20 : 0;
}
void pmuWrite(uint8_t, uint8_t) {}

BatteryStatus pmuReadBattery() {
  BatteryStatus b;
  b.present = false;
  b.charging = false;
  b.vbus = true;
  b.percent = -1;
  b.millivolts = 0;
  b.gaugePercent = -1;
  return b;
}

void pmuBatteryScreenLit(bool) {}

void pmuSoftOff() {}  // nothing to cut: the caller goes on to deep sleep (A or C wakes it)

int boardAudioSetVolume(uint8_t) {  // a piezo is on or off
  return -1;
}

void boardBegin() {
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_B, INPUT_PULLUP);
  pinMode(PIN_BTN_C, INPUT_PULLUP);
}

RawKeys boardReadKeys() {
  RawKeys k;
  k.a = digitalRead(PIN_BTN_A) == LOW;
  k.b = digitalRead(PIN_BTN_B) == LOW;
  k.c = digitalRead(PIN_BTN_C) == LOW;
  return k;
}

// The buzzer hangs off a GPIO (through ~100 ohms for a magnetic one): the audio task plays each note as an LEDC square wave and
// holds the pin low in silence. No I2S. (A PDM stream here kept the pin toggling even in silence: a magnetic buzzer then drew so
// much current that the TFT dimmed.) `i2s`, `rate` and `volume` belong to the codec boards: unused.
bool boardAudioBegin(I2SClass &i2s, uint32_t rate, uint8_t volume, const char *tag) {
  (void)i2s;
  (void)rate;
  (void)volume;
  if (!ledcAttach(PIN_PIEZO, 2000, 10)) {
    Serial.printf("[%s] LEDC on GPIO %d failed\n", tag, PIN_PIEZO);
    return false;
  }
  ledcWrite(PIN_PIEZO, 0);
  return true;
}

void boardMicOff() {}
bool boardMicOn() {
  return false;
}

void boardAudioOff() {
  ledcWrite(PIN_PIEZO, 0);
}

// The same light-sleep leftover as on the Waveshare board (see there): A and C are its wake-up pins here too.
bool boardKeysNoInterrupt() {
  bool left = false;
  for (const int pin : {PIN_BTN_A, PIN_BTN_C}) {
    if (GPIO.pin[pin].int_type || GPIO.pin[pin].int_ena)
      left = true;
    gpio_intr_disable((gpio_num_t)pin);
    gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
  }
  return left;
}

#endif

// ---- first-run setup and screen orientation -------------------------------------------------------------------------------

namespace {
constexpr const char *NVS_NAMESPACE = "tama";
constexpr uint8_t MADCTL_DEFAULT = 0x60;  // MV | MX
constexpr uint8_t MADCTL_FLIPPED = 0xA0;  // the same, turned 180 degrees

uint8_t readByte(const char *key, uint8_t fallback) {
  Preferences nvs;
  uint8_t value = fallback;
  if (nvs.begin(NVS_NAMESPACE, true))
    value = nvs.getUChar(key, fallback);
  nvs.end();
  return value;
}

bool hasKey(const char *key) {
  Preferences nvs;
  const bool found = nvs.begin(NVS_NAMESPACE, true) && nvs.isKey(key);
  nvs.end();
  return found;
}

void writeByte(const char *key, uint8_t value) {
  Preferences nvs;
  if (nvs.begin(NVS_NAMESPACE, false))
    nvs.putUChar(key, value);
  nvs.end();
}
}  // namespace

bool boardNeedsFirstRunSetup() {
#ifdef TAMA_BOARD_DEVKIT
  return false;  // no touch screen to calibrate, and the TFT's direction is fixed in DevkitPanel
#else
  return readByte("setupdone", 0) == 0 && !hasKey("touchaff");
#endif
}
void boardMarkSetupDone() {
  writeByte("setupdone", 1);
}
bool boardRotationFlipped() {
  return readByte("rotflip", 0) != 0;
}
void boardSaveRotation(bool flipped) {
  if (flipped != boardRotationFlipped())
    touchTurn();
  writeByte("rotflip", flipped ? 1 : 0);
}
uint8_t boardMadctl() {
  return boardRotationFlipped() ? MADCTL_FLIPPED : MADCTL_DEFAULT;
}
