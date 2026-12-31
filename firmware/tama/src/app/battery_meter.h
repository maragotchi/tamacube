// Battery icon and percentage in the top-right of the black frame above the game, drawn while the handheld's screen is on. With the
// picture stretched over the whole panel (display.h) it is laid over the picture at the same place.
#pragma once
#include <Arduino.h>

// Settings > Battery icon (NVS "batt_icon", one setting for every game). Auto hide shows it for 2 s each time the screen
// comes on, while it charges, and all the time below BATTERY_LOW_PERCENT. Off shows nothing until BATTERY_WARN_PERCENT: from there a red icon blinks until a charger is plugged in. Until one is chosen: auto hide.
enum BatteryIconMode : uint8_t { BATTERY_ICON_ALWAYS, BATTERY_ICON_AUTO, BATTERY_ICON_OFF, BATTERY_ICON_MODES };
constexpr int BATTERY_LOW_PERCENT = 20, BATTERY_WARN_PERCENT = 5;
BatteryIconMode batteryIconMode();
const char *batteryIconModeName();
void batteryIconNextMode();
bool batteryIconWanted();  // does the setting, with the battery as last read, put the icon on the screen now (a blink's dark half: no)

// Called from the main loop: reads the power chip every 10 s and redraws only when something changed or when
// something else painted over the strip. Hides the meter while the handheld's screen is off.
void batteryMeterTick();

// The meter as last read, painted now: for display.cpp, which paints the whole screen out of sight when it comes on and then shows it
// at once. Nothing is read here (it runs on the panel task).
void batteryMeterPaint();

// The icon (and the card mark) over a stretched picture: `rows` are whole panel rows, `count` of them from panel row y0. For display.cpp,
// on the panel task: it only copies what the main loop made ready between two pictures.
void batteryMeterOverStretched(uint16_t *rows, int y0, int count);
// The same for the panel's column x: `column` is its pixels from the panel's first row on, the high byte first. True when there was something of it.
bool batteryMeterOverColumn(uint16_t *column, int x);
constexpr int BATTERY_OVER_X = 292, BATTERY_OVER_W = 144;  // the columns they may be in

// The strip was painted over (a menu closed, the frame was redrawn): draw it again at the next tick.
void batteryMeterInvalidate();
// The frame's meter drawn into the menu's canvas (ui.h), the same picture at the same place as in the frame.
// For the game's menu page while the picture is stretched (display.h), when no frame holds the meter (the owner, 13 December).
void batteryMeterDrawInMenu();

// Testing: show a pretend battery for 10 minutes: 0..100 discharging at that percentage, 101..201 charging at n-101.
void batteryMeterPretend(int value);
void batteryMeterPrintStatus();
