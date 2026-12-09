// Power saving. Emulation is paced by wall time, so once it has caught up there is nothing to do until the next tick:
//  1. the CPU is given back for about a millisecond (the idle task halts it),
//  2. when the measured load stays low the CPU runs at 80 MHz instead of 240 MHz,
//  3. on battery, with the handheld's screen off, a low load and no sound due, the chip light-sleeps in 50 ms slices (the
//     emulated clock catches up after each wake, so alarms and attention calls still happen; A and C wake it at once, B
//     is read from the power chip on every wake).
//  4. on battery, a lit screen nobody has pressed a key for in a minute dims to about a third; any key brings it back,
//  5. on battery, the battery level is written to NVS every 10 minutes (the last 24 hours; serial 'u' prints it with the drain per hour).
// None of the first three happens while a link session needs the radio or tight timing.
#pragma once
#include <Arduino.h>

// Call at the end of every main-loop pass of an Epson-core game.
void powerSaveTick();

// Serial 'j': allow light sleep for 40 s even on USB power (the USB port may drop while it naps).
void powerAllowSleepOnUsb();

// The panel may be asleep (light sleep on battery with the handheld's screen off): wake it so the website notice can be drawn.
void powerWakePanel();

// Serial 'u': the totals kept while on battery.
void powerPrintLog();

// Call once per main-loop pass of every game: on battery, logs the battery voltage and what the board is doing to /power.csv.
void powerTestLogTick();

// For a game with its own loop (the Meets), on every pass: 80 MHz while the toy sleeps, 240 the moment it wakes. With `rest` (ahead of its
// clock) it also stands in for the loop's delay(1), and on battery light-sleeps in 50 ms slices with the panel and the speaker amplifier off.
void powerIdleStep(bool toyAsleep, bool rest);
// The sound chip is in its standby (the toy asleep): a sound queued now has to wait for it to be set up again.
bool powerSoundChipDown();

// For the Tama-Go, Friends and first-generation loops, in place of their delay(1): with the screen dark (`dark`, from the screen timer)
// the panel sleeps, the CPU goes to 80 MHz when it is mostly idle, and on battery it light-sleeps in 50 ms slices. `caughtUp` false (the
// pass could not keep up with the toy's time) puts it back to full speed for a few seconds.
void powerMonoStep(bool dark, bool caughtUp);

// For the menus, whose loops pass through none of the steps above. powerMenuRest: on every pass while a menu's screen is dark and no
// key is down (TamaBoard's menuScreenRest): the sound chip goes to its standby and, on battery, the chip light-sleeps a quarter of a
// second at a time; A and C end a sleep at once, B is read on the next pass. powerMenuAwake: when the screen comes back, the sound chip
// and the amplifier again (the menu's Volume row beeps). A touch chip found scanning sleeps for the rest and is woken after it. The
// menu and its picture stay as they were.
// The panel sleeps for the rest as well. powerMenuPanelBack, before the brightness is set again: the panel out of that sleep with the
// menu's picture pushed onto it again. powerMenuPictureLost: true once after a wake that found no menu canvas to push (the screen
// freed it after drawing): that screen draws itself again.
// powerMenuNoRest: from here to the next restart nothing rests behind a dark menu ("Load files via USB" once the drive runs: a light
// sleep stops the chip's USB port, and its screen goes through the menus' timer like any other).
void powerMenuRest();
void powerMenuNoRest();
void powerMenuPanelBack();
void powerMenuAwake();
bool powerMenuPictureLost();

// On battery: a "# <seconds> <note>" line in /power.csv (sleep / wake of the toy and the like), so a stopped log shows what came last.
void powerTestNote(const char *note);

// Serial =1 / =0: arm or cancel the automatic power test (runs once unplugged; see power.cpp). Call powerTestAutoTick every loop pass.
void powerTestArm(bool on);
// Serial =L1 / =L0: the power log to /power.csv on battery, always / only while the automatic test is armed (off by default).
void powerTestLogSet(bool on);
void powerTestAutoTick();
