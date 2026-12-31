// Sound: the Smart's sound chip is emulated into a ring buffer; a task on core 0 plays it through the ES8311 codec, stretching it in
// time (not in pitch) should the game be held up for longer than the buffer lasts.
#pragma once
#include <Arduino.h>

constexpr uint32_t SOUND_RATE = 44100;

struct SoundStats {
  uint32_t played, stretched, dry;  // windows of sound (about 12 ms each): all but the silent ones, those slowed down, and those with nothing to play
  uint32_t lowestMs;                // the least sound in hand while something played
};
SoundStats soundStats();  // since the last call

bool soundBegin();  // false when the codec does not come up (the game then runs silent)
void soundMute(bool muted);
void soundSetAsleep(bool asleep);  // amplifier off and the task resting while the game sleeps
bool soundMuted();
const char *soundVolumeName();  // the volume chosen in the menu: Off, Low, Medium or High; kept across restarts
void soundNextVolume();         // the next level, saved, with a short beep at it: the game is paused while the menu is open
void soundCaptureStart(uint32_t samples);  // testing: record this many samples of the sound (mono 16-bit, SOUND_RATE)
void soundCapturePoll();                   // sends a finished recording over serial; holds up the emulation while it does
