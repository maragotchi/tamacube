// Shake the board hard: a screenshot of the toy's screen onto the card, as in the Tamagotchi and Smart apps (Settings > Device > Shake
// screenshot; what counts as a shake and how the picture is written: TamaBoard's board_shake.h and board_shot.h).
#pragma once

void shakePoll();         // from the task that reads the keys: the motion sensor, every 16 ms while the toy is on and no menu is open
void screenshotNow();     // one now, without a shake
void screenshotPoll();    // from the loop task: has one that was taken written to the card
void screenshotFinish();  // returns when none is being written any more: before the board restarts

// The Replay mod (TamaBoard's board_replay.h): recorded by the display's task, written to the card with the screenshots.
void replayBegin();   // at the start
bool replayWanted();  // the mod is on and the board has a touch screen
