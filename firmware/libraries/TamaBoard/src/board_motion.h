// The board's motion sensor: a QMI8658 at 0x6B on the shared I2C bus, on the 2.16 and the 1.54 (none on the breadboard unit). Only its
// accelerometer, at +-8 g and 62.5 readings a second. For the Smart's and the Pix's apps; the Tamagotchi app's shake.cpp has its own.
#pragma once
#include <stdint.h>

constexpr int BOARD_MOTION_ONE_G = 4096;         // what a reading of 1 g is
constexpr uint32_t BOARD_MOTION_EVERY_MS = 16;   // a new reading is there this often; taking one keeps the bus for 0.25 ms

bool boardMotionFound();         // the sensor is there: looked for, and set up, at the first call. It is left off
bool boardMotionOn();            // it is measuring
void boardMotionSet(bool on);    // off with the screen, and before a restart into another app (off: a few microamps)
bool boardMotionRead(int16_t xyz[3]);  // false: off, missing, or it did not answer
