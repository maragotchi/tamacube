#include "board_motion.h"

#include <Arduino.h>
#include <Wire.h>

constexpr uint8_t ADDRESS = 0x6B;
constexpr uint8_t REG_WHO_AM_I = 0x00, REG_CTRL1 = 0x02, REG_CTRL2 = 0x03, REG_CTRL7 = 0x08, REG_AX_L = 0x35;
constexpr uint8_t WHO_AM_I = 0x05;
constexpr uint8_t CTRL1_AUTO_INCREMENT = 0x40;      // little-endian data, the register number steps on by itself
constexpr uint8_t CTRL2_8G_62HZ = (2 << 4) | 0x07;  // +-8 g, 62.5 readings a second

enum class Chip : uint8_t { Unknown, Missing, Off, On };
static Chip chip = Chip::Unknown;

static bool writeRegister(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(ADDRESS);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

static bool readRegisters(uint8_t reg, uint8_t *out, uint8_t n) {
  Wire.beginTransmission(ADDRESS);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(ADDRESS, n) != n)
    return false;
  for (uint8_t i = 0; i < n; i++)
    out[i] = Wire.read();
  return true;
}

bool boardMotionFound() {
  if (chip == Chip::Unknown) {
    uint8_t id = 0;
    const bool there = readRegisters(REG_WHO_AM_I, &id, 1) && id == WHO_AM_I && writeRegister(REG_CTRL1, CTRL1_AUTO_INCREMENT) &&
                       writeRegister(REG_CTRL2, CTRL2_8G_62HZ) && writeRegister(REG_CTRL7, 0);
    chip = there ? Chip::Off : Chip::Missing;
    Serial.printf("[motion] %s (id %02x)\n", there ? "sensor found" : "no sensor", id);
  }
  return chip != Chip::Missing;
}

bool boardMotionOn() {
  return chip == Chip::On;
}

void boardMotionSet(bool on) {
  if (!boardMotionFound() || on == (chip == Chip::On))
    return;
  if (writeRegister(REG_CTRL7, on))
    chip = on ? Chip::On : Chip::Off;
}

bool boardMotionRead(int16_t xyz[3]) {
  uint8_t raw[6];
  if (chip != Chip::On || !readRegisters(REG_AX_L, raw, sizeof raw))
    return false;
  for (int i = 0; i < 3; i++)
    xyz[i] = (int16_t)(raw[2 * i] | raw[2 * i + 1] << 8);
  return true;
}
