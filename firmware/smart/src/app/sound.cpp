#include "sound.h"

#include <ESP_I2S.h>
#include <Preferences.h>
#include <TamaBoard.h>
#include <board_volume.h>
#include <board_serial.h>

#include "../core/smart_if.h"
#include "pacer.h"
#include "screen.h"

extern Preferences prefs;  // smart.ino

constexpr int CODEC_LOUDEST = 70;  // at 100 percent (board_volume.h)
constexpr const char *VOLUME_BEFORE_KEY = "smvol";  // the setting of before 31 December
constexpr int BEEP_SAMPLES = SOUND_RATE / 8, BEEP_HALF_PERIOD = SOUND_RATE / 1332 / 2, BEEP_LEVEL = 16000;  // like the game's own menu sound
constexpr int BLOCK_SAMPLES = 256;
constexpr int INPUT_SAMPLES = 16384;
constexpr int OVERLAP_SAMPLES = 256, STEP_SAMPLES = 2 * BLOCK_SAMPLES, WINDOW_SAMPLES = STEP_SAMPLES + OVERLAP_SAMPLES;
constexpr int SEARCH_SAMPLES = 128;  // how far a window may move to fit: a period of the lowest tones
constexpr int MIN_STEP = STEP_SAMPLES * 2 / 5;  // the most stretching: the sound lasts 2.5 times as long
constexpr int MIN_FILL = MIN_STEP + WINDOW_SAMPLES + SEARCH_SAMPLES + STEP_SAMPLES / 10;  // what a window needs
// What silence builds the buffer up to. It is also how long after the picture a sound is heard, so it is short, and longer only where it
// has to be: each time a sound had to be slowed down it grows (a slow card, a busy board), and it shrinks again in the silences after.
constexpr int TARGET_FILL = 3200, TARGET_MOST = 6400;  // about 73 and 145 ms
constexpr int TARGET_RAISE = 300;
constexpr int PAUSE_SPARE = STEP_SAMPLES + 512;  // so much more than the target is taken out of a pause; the 512: the game runs 10 ms at a time
constexpr int SOUND_SPARE = 4000;  // and so much more out of a sound, a little at a time: only when no pause comes for a long time
constexpr int LOW_FILL = MIN_FILL + STEP_SAMPLES / 2;  // below this a sound has outrun the buffer: it is stretched, more the closer it gets to MIN_FILL
constexpr int STALL_FILL = WINDOW_SAMPLES + SEARCH_SAMPLES + 8;  // less than one window to play: nothing to stretch
constexpr int SILENCE_LEVEL = 16;
constexpr int LONG_PAUSE_WINDOWS = 22;  // about 250 ms of silence

static I2SClass i2s;
static volatile bool muted = false;
static int volumeLevel = 6;
static volatile bool volumeOff = false;
static volatile int beepLeft = 0;
static volatile bool asleep = false;
constexpr uint32_t ASLEEP_POLL_MS = 20;

void soundMute(bool m) {
  muted = m;
}
bool soundMuted() {
  return muted;
}

void soundSetAsleep(bool now) {
  asleep = now;
  digitalWrite(PA, now ? LOW : HIGH);  // the amplifier's input floats when the I2S clock stops in light sleep: a hum
}

int soundVolume() {
  return volumeLevel;
}

void soundSetVolume(int steps) {
  volumeLevel = steps;
  volumeOff = volumeLevel == 0;
  const int codecNow = boardAudioSetVolume(boardVolumeCodec(volumeLevel, CODEC_LOUDEST));
  boardVolumeWrite(prefs, volumeLevel);
  beepLeft = BEEP_SAMPLES;
  Serial.printf("[smart] volume %d%% (codec %d)\n", volumeLevel * 10, codecNow);
}

static volatile uint32_t playedWindows = 0, stretchedWindows = 0, dryWindows = 0, lowestFill = UINT32_MAX;

SoundStats soundStats() {
  const uint32_t lowest = lowestFill;
  const SoundStats s = {playedWindows, stretchedWindows, dryWindows, lowest == UINT32_MAX ? 0 : lowest * 1000 / SOUND_RATE};
  playedWindows = stretchedWindows = dryWindows = 0;
  lowestFill = UINT32_MAX;
  return s;
}

static void addBeep(int16_t *out, int samples) {
  static int phase = 0;
  for (int i = 0; i < samples && beepLeft > 0; i++, beepLeft = beepLeft - 1)
    out[i] = (int16_t)((phase++ / BEEP_HALF_PERIOD) & 1 ? -BEEP_LEVEL : BEEP_LEVEL);
}

// A recording of the sound on its way to the codec (made before muting, so a muted board can be tested in silence).
static int16_t *volatile captureBuffer = NULL;
static volatile uint32_t captureUsed = 0, captureWanted = 0;
static uint32_t captureT0 = 0, captureT1 = 0;

void soundCaptureStart(uint32_t samples) {
  if (captureBuffer)
    return;
  int16_t *b = (int16_t *)heap_caps_malloc(samples * 2, MALLOC_CAP_SPIRAM);
  if (!b)
    return;
  captureUsed = 0;
  captureWanted = samples;
  captureT0 = millis();
  captureBuffer = b;
  Serial.printf("[pcm] recording %u\n", (unsigned)samples);
}

void soundCapturePoll() {
  if (!captureBuffer || captureUsed < captureWanted)
    return;
  Serial.printf("[pcm] samples %u ms %u speed %.3f#", (unsigned)captureUsed, (unsigned)(captureT1 - captureT0),
                pacerSpeed());
  boardSerialSend((const uint8_t *)captureBuffer, (size_t)captureUsed * 2);
  Serial.println();
  free(captureBuffer);
  captureBuffer = NULL;
}

// The game's sound comes at SOUND_RATE of emulated time, in bursts, and stops while the game waits for the card. The time lost is taken
// out of the pauses between sounds: the read position waits there while the buffer fills, and a sound then plays at its true length from
// the buffer. Only a sound that outruns the buffer is stretched, by overlapping windows of it (the emptier the buffer, the less the read
// position moves per window), which keeps its pitch.
static int16_t *input, *tail, *window;  // PSRAM: internal RAM is full
static int inputStart = 0, inputEnd = 0;
static int targetFill = TARGET_FILL;

// Where in the input the next window fits best on what was played last.
static int bestStart(int nominal) {
  int64_t best = INT64_MIN;
  int bestAt = nominal;
  for (int at = max(inputStart, nominal - SEARCH_SAMPLES); at <= nominal + SEARCH_SAMPLES; at += 2) {
    int64_t match = 0;
    for (int i = 0; i < OVERLAP_SAMPLES; i += 2)
      match += tail[i] * input[at + i];
    if (match > best) {
      best = match;
      bestAt = at;
    }
  }
  return bestAt;
}

static bool silent(int from, int to) {
  for (int i = from; i < to && i < inputEnd; i++)
    if (abs(input[i]) > SILENCE_LEVEL)
      return false;
  return true;
}

static void fadeOutTail(int16_t *out) {
  for (int i = 0; i < OVERLAP_SAMPLES; i++) {
    out[i] = (int16_t)(tail[i] * (OVERLAP_SAMPLES - i) / OVERLAP_SAMPLES);
    tail[i] = 0;
  }
  memset(out + OVERLAP_SAMPLES, 0, (STEP_SAMPLES - OVERLAP_SAMPLES) * sizeof(int16_t));
}

// The next STEP_SAMPLES of sound.
static void stretchNext(int16_t *out) {
  if (inputStart > INPUT_SAMPLES / 2) {
    memmove(input, input + inputStart, (inputEnd - inputStart) * sizeof(int16_t));
    inputEnd -= inputStart;
    inputStart = 0;
  }
  inputEnd += sm_audio_pop(input + inputEnd, INPUT_SAMPLES - inputEnd);
  const int fill = inputEnd - inputStart;
  static bool tailSilent = true;
  const int next = inputStart + STEP_SAMPLES;
  static int quietWindows = 0;
  const bool catchUp = fill > targetFill + (quietWindows >= LONG_PAUSE_WINDOWS ? PAUSE_SPARE : SOUND_SPARE);
  if (fill < STALL_FILL) {  // the emulation is stalled: fade out what was playing and wait
    if (!tailSilent)
      dryWindows = dryWindows + 1;
    fadeOutTail(out);
    tailSilent = true;
    return;
  }
  if (silent(next, next + WINDOW_SAMPLES + (catchUp ? STEP_SAMPLES : 0))) {
    quietWindows++;
    if (targetFill > TARGET_FILL)
      targetFill--;
    // A rest inside a melody plays at its length, or the rhythm limps: only a real pause, or an emptying buffer, waits.
    if (fill >= targetFill || (quietWindows < LONG_PAUSE_WINDOWS && fill >= LOW_FILL))
      inputStart += catchUp ? 2 * STEP_SAMPLES : STEP_SAMPLES;
    fadeOutTail(out);
    tailSilent = true;
    return;
  }
  quietWindows = 0;
  playedWindows = playedWindows + 1;
  lowestFill = min((uint32_t)lowestFill, (uint32_t)fill);
  int start = next;
  if (fill < LOW_FILL) {
    stretchedWindows = stretchedWindows + 1;
    targetFill = min(targetFill + TARGET_RAISE, TARGET_MOST);
    // below MIN_FILL it moves as far as the buffer allows: a brief heavy stretch is heard less than a gap
    const int moved = fill < MIN_FILL ? fill - STALL_FILL : MIN_STEP + (STEP_SAMPLES - MIN_STEP) * (fill - MIN_FILL) / (LOW_FILL - MIN_FILL);
    start = bestStart(inputStart + moved);
  } else if (catchUp) {  // too far behind the game: catch up a little
    start = bestStart(next + STEP_SAMPLES / 10);
  }
  if (tailSilent) {  // after silence a sound starts as it is: nothing to blend into
    memcpy(out, input + start, OVERLAP_SAMPLES * sizeof(int16_t));
    tailSilent = false;
  } else {
    for (int i = 0; i < OVERLAP_SAMPLES; i++)
      out[i] = (int16_t)((tail[i] * (OVERLAP_SAMPLES - i) + input[start + i] * i) / OVERLAP_SAMPLES);
  }
  memcpy(out + OVERLAP_SAMPLES, input + start + OVERLAP_SAMPLES, (STEP_SAMPLES - OVERLAP_SAMPLES) * sizeof(int16_t));
  memcpy(tail, input + start + STEP_SAMPLES, OVERLAP_SAMPLES * sizeof(int16_t));
  inputStart = start;
}

// ---- the microphone ----------------------------------------------------------------------------------------------------------------
// On only while the pet's SPEAK listens, and off again with it, in a menu and when the game sleeps. Nothing it hears is kept or sent: every
// MIC_WINDOW samples give one number, how loud it was, and the game only asks whether that is a voice.
constexpr int MIC_WINDOW = SOUND_RATE / 28;       // about 35 ms: a game step, and more than a wave of the lowest voice
constexpr int MIC_SETTLE = SOUND_RATE * 3 / 20;   // 150 ms after it is switched on: its own thump
constexpr int MIC_GAIN = 8;                       // a peak of 2048 (-24 dB of full scale) is a voice to the game
constexpr int MIC_REPORT_WINDOWS = 28;            // a line about once a second

static bool micOn = false;
static int micSkip = 0, micCount = 0, micWindows = 0, micLoudest = 0, micQuietest = 0;
static int micLow[2], micHigh[2];

static void micForget() {
  micCount = 0;
  for (int side = 0; side < 2; side++) {
    micLow[side] = INT16_MAX;
    micHigh[side] = INT16_MIN;
  }
}

static void micForgetReport() {
  micWindows = micLoudest = 0;
  micQuietest = INT16_MAX;
}

static void micSwitch(bool on) {
  sm_mic_level(0);
  if (on) {
    const bool ok = boardMicOn();
    Serial.printf("[mic] on for SPEAK%s\n", ok ? "" : ": the microphone chip did not take its set-up");
  } else {
    boardMicOff();
  }
  micOn = on;
  micSkip = MIC_SETTLE;
  micForget();
  micForgetReport();
}

static void micWindowDone() {
  const int peak = max(micHigh[0] - micLow[0], micHigh[1] - micLow[1]) / 2;  // (half of low to high: a steady offset is no sound)
  sm_mic_level(peak * MIC_GAIN);
  micForget();
  micLoudest = max(micLoudest, peak);
  micQuietest = min(micQuietest, peak);
  if (++micWindows == MIC_REPORT_WINDOWS) {
    Serial.printf("[mic] quietest %d, loudest %d (a voice from %d)\n", micQuietest, micLoudest, 0x4000 / MIC_GAIN);
    micForgetReport();
  }
}

// Everything that has come in since the last time, through `block` (free to use). It comes in the driver's own pieces, smaller than a block:
// a read that does not fill the block still brought what it says it did.
static void micListen(int16_t *block, size_t bytes) {
  size_t got;
  do {
    got = 0;
    i2s_channel_read(i2s.rxChan(), block, bytes, &got, 0);
    const int samples = got / (2 * sizeof(int16_t));
    for (int i = 0; i < samples; i++) {
      if (micSkip > 0) {
        micSkip--;
        continue;
      }
      for (int side = 0; side < 2; side++) {
        micLow[side] = min<int>(micLow[side], block[2 * i + side]);
        micHigh[side] = max<int>(micHigh[side], block[2 * i + side]);
      }
      if (++micCount == MIC_WINDOW)
        micWindowDone();
    }
  } while (got == bytes);
}

static void soundTask(void *) {
  // In PSRAM beside the app's other sound buffers: internal RAM is full, and as a static this 1 KB block no longer linked (the I2S driver
  // copies what it is given into its own buffers).
  constexpr size_t STEREO_BYTES = BLOCK_SAMPLES * 2 * sizeof(int16_t);
  int16_t *stereo = (int16_t *)heap_caps_malloc(STEREO_BYTES, MALLOC_CAP_SPIRAM);
  if (!stereo) {
    Serial.println("[sound] no memory for the output block: no sound");
    vTaskDelete(NULL);
  }
  for (;;) {
    if (micOn != (sm_mic_wanted() && !asleep && !screenMenuOpen()))
      micSwitch(!micOn);
    if (asleep) {
      vTaskDelay(pdMS_TO_TICKS(ASLEEP_POLL_MS));
      continue;
    }
    stretchNext(window);
    addBeep(window, STEP_SAMPLES);
    for (int block = 0; block < STEP_SAMPLES / BLOCK_SAMPLES; block++) {
      const int16_t *mono = window + block * BLOCK_SAMPLES;
      for (int i = 0; i < BLOCK_SAMPLES; i++) {
        const int16_t v = muted || volumeOff ? 0 : mono[i];
        stereo[2 * i] = stereo[2 * i + 1] = v;
      }
      if (captureBuffer && captureUsed < captureWanted) {
        for (int i = 0; i < BLOCK_SAMPLES && captureUsed < captureWanted; i++) {
          captureBuffer[captureUsed] = mono[i];
          captureUsed = captureUsed + 1;
        }
        if (captureUsed >= captureWanted)
          captureT1 = millis();
      }
      i2s.write((uint8_t *)stereo, STEREO_BYTES);
      if (micOn)
        micListen(stereo, STEREO_BYTES);
    }
  }
}

bool soundBegin() {
  input = (int16_t *)heap_caps_calloc(INPUT_SAMPLES + OVERLAP_SAMPLES + STEP_SAMPLES, sizeof(int16_t), MALLOC_CAP_SPIRAM);
  if (!input)
    return false;
  tail = input + INPUT_SAMPLES;
  window = tail + OVERLAP_SAMPLES;
  volumeLevel = boardVolumeRead(prefs, VOLUME_BEFORE_KEY);
  volumeOff = volumeLevel == 0;
  if (!boardAudioBegin(i2s, SOUND_RATE, boardVolumeCodec(volumeLevel, CODEC_LOUDEST), "smart"))
    return false;
  xTaskCreatePinnedToCore(soundTask, "audio", 4096, NULL, 2, NULL, 0);
  return true;
}
