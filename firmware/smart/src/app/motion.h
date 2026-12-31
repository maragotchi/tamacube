// The board's motion sensor (a QMI8658: on the 2.16 and the 1.54, none on the breadboard unit) as the one in the Smart: it counts the steps
// of the day and plays the two games that are played by shaking, Shake to Wash and Groove. sm_motion() in smart_if.h hands it over.
// A hard shake takes a screenshot, as in the Tamagotchi app (Settings > Device > Shake screenshot), but not in those games: it would go
// off in the middle of them (the owner, 24 December).
#pragma once

void motionPoll();            // from the task that reads the keys and the touch screen: a reading every 16 ms, 0.25 ms of the shared bus
void motionSetAsleep(bool);   // off with the screen, and before a restart into another app (off: a few microamps)
void motionScreenshot();      // console 'o': a screenshot onto the card, as a hard shake takes one
void motionPrint();           // console 'm': what it says now, and the steps counted today
void motionSimulate(int hz, int tenthsOfG, unsigned ms);  // console 'm<hz>,<tenths of a g>,<ms>': as if the board were shaken

// The Replay mod (TamaBoard's board_replay.h): recorded by the picture's task, written to the card by the save task.
void replayBegin();   // at the start
bool replayWanted();  // the mod is on and the board has a touch screen
